#include "acp/connection.hpp"
#include "acp/log.hpp"

#include <algorithm>

namespace acp {

    ClientConnection::ClientConnection(Client& client, std::unique_ptr<Transport> transport)
        : client_(client), process_(dynamic_cast<ProcessTransport*>(transport.get())),
          endpoint_(std::move(transport), *this) {
        endpoint_.start();
    }

    ClientConnection::ClientConnection(Client& client, v2::Client& v2client,
                                       std::unique_ptr<Transport> transport)
        : client_(client), v2client_(&v2client),
          process_(dynamic_cast<ProcessTransport*>(transport.get())),
          endpoint_(std::move(transport), *this) {
        endpoint_.start();
    }

    ClientConnection::~ClientConnection() {
        stop();
    }

    std::pair<std::unique_ptr<ClientConnection>, std::string>
    ClientConnection::spawn(Client& client, const std::vector<std::string>& argv,
                            const SpawnOptions& options) {
        SpawnOptions opts = options;
        if (!opts.onStderr) {
            opts.onStderr = [&client](const std::string& line) { client.agentStderr(line); };
        }
        auto [transport, err] = ProcessTransport::spawn(argv, opts);
        if (!transport) {
            return {nullptr, err};
        }
        return {std::make_unique<ClientConnection>(client, std::move(transport)), ""};
    }

    std::pair<std::unique_ptr<ClientConnection>, std::string>
    ClientConnection::spawn(Client& client, v2::Client& v2client,
                            const std::vector<std::string>& argv, const SpawnOptions& options) {
        SpawnOptions opts = options;
        if (!opts.onStderr) {
            opts.onStderr = [&client](const std::string& line) { client.agentStderr(line); };
        }
        auto [transport, err] = ProcessTransport::spawn(argv, opts);
        if (!transport) {
            return {nullptr, err};
        }
        return {std::make_unique<ClientConnection>(client, v2client, std::move(transport)), ""};
    }

    // ---------------------------------------------------------------- handshake

    namespace {
        Response failed(int code, const std::string& message, json data = json()) {
            Response r;
            r.error = RpcError{code, message, std::move(data)};
            return r;
        }
        // an answer to the v2 offer that a v1 initialize may still get past
        bool fallsBackToV1(const Response& r) {
            if (r.ok()) {
                return getInt(r.result, "protocolVersion") == 1;
            }
            if (r.error->code == ErrorCode::InvalidParams) { // a strict v1 agent reading v2 params
                return true;
            }
            if (r.error->code != v2::ErrorCode::UnsupportedProtocolVersion) {
                return false;
            }
            const json supported = getArray(r.error->data, "supported");
            return supported.empty() ||
                   std::find(supported.begin(), supported.end(), 1) != supported.end();
        }
    } // namespace

    std::future<Response> ClientConnection::handshake(const Handshake& hs,
                                                      ResponseCallback callback) {
        // callbacks run on the reader thread, so the steps chain there and the
        // caller's future is settled once, at the end
        auto promise = std::make_shared<std::promise<Response>>();
        auto future = promise->get_future();
        auto finish = [this, promise, callback](Response r, int version) {
            version_ = version; // before the callback: later traffic is parsed by it
            if (callback) {
                callback(r);
            }
            promise->set_value(std::move(r));
        };
        version_ = 0;

        InitializeRequest v1;
        v1.protocolVersion = kProtocolVersion;
        v1.clientCapabilities = hs.capabilities;
        v1.clientInfo = hs.info;
        v1.meta = hs.meta;
        // fallback: a v1 agent may refuse a second initialize; the caller reconnects
        auto sendV1 = [this, v1, finish](bool fallback) {
            request("initialize", v1.toJson(), [finish, fallback](Response r) {
                if (r.ok()) {
                    finish(std::move(r), 1);
                } else if (fallback) {
                    finish(failed(v2::ErrorCode::ReconnectWithV1,
                                  "the agent speaks ACP v1 but refused a second initialize: "
                                  "reconnect with Protocol::V1",
                                  r.error->toJson()),
                           0);
                } else {
                    finish(std::move(r), 0);
                }
            });
        };
        if (hs.protocol == Protocol::V1 || !v2client_) {
            if (hs.protocol == Protocol::V2) {
                finish(failed(ErrorCode::InvalidRequest, "Protocol::V2 needs a v2::Client"), 0);
            } else {
                sendV1(false);
            }
            return future;
        }

        v2::InitializeRequest offer;
        offer.info = hs.info;
        offer.capabilities = v2::ClientCapabilities::from(hs.capabilities);
        offer.meta = hs.meta;
        const bool autoFallback = hs.protocol == Protocol::Auto;
        request("initialize", offer.toJson(), [finish, sendV1, autoFallback](Response r) {
            if (r.ok() && getInt(r.result, "protocolVersion") == v2::kProtocolVersion) {
                finish(std::move(r), 2);
                return;
            }
            if (autoFallback && fallsBackToV1(r)) {
                if (!r.ok() && r.error->code == ErrorCode::InvalidParams) {
                    // from a v2 agent this would mean the offer itself is malformed
                    log(LogLevel::Warn, "v2 initialize refused as invalid params (" +
                                            r.error->describe() + "), trying v1");
                }
                sendV1(true);
                return;
            }
            if (r.ok()) { // above the offer, or a version this client has no fallback to
                const int picked = getInt(r.result, "protocolVersion");
                finish(failed(ErrorCode::InvalidRequest,
                              "the agent selected unsupported protocol version " +
                                  std::to_string(picked),
                              {{"selected", picked}}),
                       0);
                return;
            }
            finish(std::move(r), 0);
        });
        return future;
    }

    void ClientConnection::stop() {
        endpoint_.close(); // a ProcessTransport's close() terminates the agent
    }

    bool ClientConnection::isRunning() const {
        return endpoint_.isOpen() && (!process_ || !process_->processExited());
    }

    // ---------------------------------------------------------------- client → agent

    std::future<Response> ClientConnection::initialize(const ClientCapabilities& capabilities,
                                                       int protocolVersion,
                                                       ResponseCallback callback) {
        return request(
            "initialize",
            {{"protocolVersion", protocolVersion}, {"clientCapabilities", capabilities.toJson()}},
            std::move(callback));
    }

    std::future<Response> ClientConnection::initialize(const InitializeRequest& req,
                                                       ResponseCallback callback) {
        return request("initialize", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::authenticate(const std::string& methodId,
                                                         ResponseCallback callback) {
        return request("authenticate", {{"methodId", methodId}}, std::move(callback));
    }

    std::future<Response> ClientConnection::newSession(const std::string& cwd,
                                                       const json& mcpServers,
                                                       ResponseCallback callback) {
        return request("session/new", {{"cwd", cwd}, {"mcpServers", mcpServers}},
                       std::move(callback));
    }

    std::future<Response> ClientConnection::newSession(const NewSessionRequest& req,
                                                       ResponseCallback callback) {
        return request("session/new", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::loadSession(const std::string& sessionId,
                                                        const std::string& cwd,
                                                        const json& mcpServers,
                                                        ResponseCallback callback) {
        return request("session/load",
                       {{"sessionId", sessionId}, {"cwd", cwd}, {"mcpServers", mcpServers}},
                       std::move(callback));
    }

    std::future<Response> ClientConnection::loadSession(const LoadSessionRequest& req,
                                                        ResponseCallback callback) {
        return request("session/load", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::prompt(const std::string& sessionId,
                                                   const json& contentBlocks,
                                                   ResponseCallback callback) {
        return request("session/prompt", {{"sessionId", sessionId}, {"prompt", contentBlocks}},
                       std::move(callback));
    }

    std::future<Response> ClientConnection::prompt(const PromptRequest& req,
                                                   ResponseCallback callback) {
        return request("session/prompt", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::setSessionMode(const std::string& sessionId,
                                                           const std::string& modeId,
                                                           ResponseCallback callback) {
        return request("session/set_mode", {{"sessionId", sessionId}, {"modeId", modeId}},
                       std::move(callback));
    }

    std::future<Response> ClientConnection::setSessionConfigOption(const std::string& sessionId,
                                                                   const std::string& configId,
                                                                   json value,
                                                                   ResponseCallback callback) {
        return request(
            "session/set_config_option",
            {{"sessionId", sessionId}, {"configId", configId}, {"value", std::move(value)}},
            std::move(callback));
    }

    std::future<Response> ClientConnection::listSessions(const ListSessionsRequest& req,
                                                         ResponseCallback callback) {
        return request("session/list", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::deleteSession(const std::string& sessionId,
                                                          ResponseCallback callback) {
        return request("session/delete", {{"sessionId", sessionId}}, std::move(callback));
    }

    std::future<Response> ClientConnection::resumeSession(const ResumeSessionRequest& req,
                                                          ResponseCallback callback) {
        return request("session/resume", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::closeSession(const std::string& sessionId,
                                                         ResponseCallback callback) {
        return request("session/close", {{"sessionId", sessionId}}, std::move(callback));
    }

    std::future<Response> ClientConnection::logout(ResponseCallback callback) {
        return request("logout", json::object(), std::move(callback));
    }

    void ClientConnection::cancel(const std::string& sessionId) {
        notify("session/cancel", {{"sessionId", sessionId}});
    }

    void ClientConnection::respondPermission(const json& rpcId, const std::string& optionId) {
        respond(rpcId, (optionId.empty() ? RequestPermissionResponse::cancelled()
                                         : RequestPermissionResponse::selected(optionId))
                           .toJson());
    }

    // ---------------------------------------------------------------- v2 client → agent

    std::future<Response> ClientConnection::authLogin(const std::string& methodId,
                                                      ResponseCallback callback) {
        return request("auth/login", v2::LoginAuthRequest{methodId, {}}.toJson(),
                       std::move(callback));
    }

    std::future<Response> ClientConnection::authLogout(ResponseCallback callback) {
        return request("auth/logout", json::object(), std::move(callback));
    }

    std::future<Response> ClientConnection::newSession(const v2::NewSessionRequest& req,
                                                       ResponseCallback callback) {
        return request("session/new", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::resumeSession(const v2::ResumeSessionRequest& req,
                                                          ResponseCallback callback) {
        return request("session/resume", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::prompt(const v2::PromptRequest& req,
                                                   ResponseCallback callback) {
        return request("session/prompt", req.toJson(), std::move(callback));
    }

    std::future<Response>
    ClientConnection::setSessionConfigOption(const v2::SetSessionConfigOptionRequest& req,
                                             ResponseCallback callback) {
        return request("session/set_config_option", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::cancelToolCall(const std::string& sessionId,
                                                           const std::string& toolCallId,
                                                           ResponseCallback callback) {
        return request("tool_call/cancel",
                       v2::CancelToolCallRequest{sessionId, toolCallId, {}}.toJson(),
                       std::move(callback));
    }

    std::future<Response> ClientConnection::cancelTerminal(const std::string& sessionId,
                                                           const std::string& terminalId,
                                                           ResponseCallback callback) {
        return request("terminal/cancel",
                       v2::CancelTerminalRequest{sessionId, terminalId, {}}.toJson(),
                       std::move(callback));
    }

    void ClientConnection::cancelRequest(const json& requestId) {
        notify("$/cancel_request", v2::CancelRequestNotification{requestId, {}}.toJson());
    }

    std::future<Response> ClientConnection::request(const std::string& method, json params,
                                                    ResponseCallback callback, json* idOut) {
        return endpoint_.request(method, std::move(params), std::move(callback), idOut);
    }
    void ClientConnection::notify(const std::string& method, json params) {
        endpoint_.notify(method, std::move(params));
    }
    void ClientConnection::respond(const json& id, json result) {
        endpoint_.respond(id, std::move(result));
    }
    void ClientConnection::respondError(const json& id, int code, const std::string& message) {
        endpoint_.respondError(id, code, message);
    }

    // ---------------------------------------------------------------- agent → client

    void ClientConnection::onRequest(const json& id, const std::string& method,
                                     const json& params) {
        if (version_ == 2 && v2client_) {
            onV2Request(id, method, params);
            return;
        }
        if (method == "session/request_permission") {
            // answered by the host whenever the user decides; no response here
            PermissionRequest req;
            static_cast<RequestPermissionRequest&>(req) =
                RequestPermissionRequest::fromJson(params);
            req.rpcId = id;
            client_.requestPermission(req);
            return;
        }
        json result;
        if (method == "fs/read_text_file") {
            result = client_.readTextFile(ReadTextFileRequest::fromJson(params)).toJson();
        } else if (method == "fs/write_text_file") {
            result = client_.writeTextFile(WriteTextFileRequest::fromJson(params)).toJson();
        } else if (method == "terminal/create") {
            result = client_.createTerminal(CreateTerminalRequest::fromJson(params)).toJson();
        } else if (method == "terminal/output") {
            result = client_.terminalOutput(TerminalOutputRequest::fromJson(params)).toJson();
        } else if (method == "terminal/release") {
            result = client_.releaseTerminal(ReleaseTerminalRequest::fromJson(params)).toJson();
        } else if (method == "terminal/wait_for_exit") {
            result =
                client_.waitForTerminalExit(WaitForTerminalExitRequest::fromJson(params)).toJson();
        } else if (method == "terminal/kill") {
            result = client_.killTerminal(KillTerminalRequest::fromJson(params)).toJson();
        } else if (method == "elicitation/create") {
            result = client_.createElicitation(CreateElicitationRequest::fromJson(params)).toJson();
        } else {
            result = client_.extRequest(method, params);
        }
        respond(id, std::move(result));
    }

    void ClientConnection::onNotification(const std::string& method, const json& params) {
        if (version_ == 2 && v2client_) {
            onV2Notification(method, params);
            return;
        }
        if (method == "session/update") {
            client_.sessionUpdate(SessionNotification::fromJson(params));
        } else if (method == "elicitation/complete") {
            client_.completeElicitation(CompleteElicitationNotification::fromJson(params));
        } else {
            client_.extNotification(method, params);
        }
    }

    void ClientConnection::onClosed() {
        client_.agentExited();
    }

    // ---------------------------------------------------------------- v2 agent → client

    void ClientConnection::onV2Request(const json& id, const std::string& method,
                                       const json& params) {
        if (method == "session/request_permission") {
            v2::PermissionRequest req;
            static_cast<v2::RequestPermissionRequest&>(req) =
                v2::RequestPermissionRequest::fromJson(params);
            req.rpcId = id;
            v2client_->requestPermission(req);
            return;
        }
        json result;
        if (method == "elicitation/create") {
            result = v2client_->createElicitation(v2::CreateElicitationRequest::fromJson(params))
                         .toJson();
        } else {
            result = v2client_->extRequest(method, params); // fs/* and terminal/* are gone
        }
        respond(id, std::move(result));
    }

    void ClientConnection::onV2Notification(const std::string& method, const json& params) {
        if (method == "session/update") {
            v2client_->sessionUpdate(v2::SessionNotification::fromJson(params));
        } else if (method == "$/cancel_request") {
            v2client_->cancelRequest(v2::CancelRequestNotification::fromJson(params));
        } else if (method == "elicitation/complete") {
            v2client_->completeElicitation(CompleteElicitationNotification::fromJson(params));
        } else {
            v2client_->extNotification(method, params);
        }
    }

} // namespace acp
