#include "acp/agent.hpp"

namespace acp {

    AgentConnection::AgentConnection(Agent& agent, std::unique_ptr<Transport> transport)
        : agent_(&agent), endpoint_(std::move(transport), *this) {
        endpoint_.start();
    }

    AgentConnection::AgentConnection(v2::Agent& agent, std::unique_ptr<Transport> transport)
        : v2agent_(&agent), endpoint_(std::move(transport), *this) {
        endpoint_.start();
    }

    AgentConnection::AgentConnection(Agent& v1, v2::Agent& v2,
                                     std::unique_ptr<Transport> transport)
        : agent_(&v1), v2agent_(&v2), endpoint_(std::move(transport), *this) {
        endpoint_.start();
    }

    AgentConnection::~AgentConnection() {
        close();
    }

    void AgentConnection::run() {
        std::unique_lock lock(doneMutex_);
        doneCv_.wait(lock, [this] { return done_; });
    }

    void AgentConnection::close() {
        endpoint_.close();
        std::lock_guard lock(doneMutex_);
        done_ = true;
        doneCv_.notify_all();
    }

    bool AgentConnection::isOpen() const {
        return endpoint_.isOpen();
    }

    // ---------------------------------------------------------------- agent → client

    void AgentConnection::sessionUpdate(const std::string& sessionId, const SessionUpdate& update) {
        SessionNotification n;
        n.sessionId = sessionId;
        n.update = update;
        sessionUpdate(n);
    }

    void AgentConnection::sessionUpdate(const SessionNotification& notification) {
        notify("session/update", notification.toJson());
    }

    std::future<Response> AgentConnection::requestPermission(const RequestPermissionRequest& req,
                                                             ResponseCallback callback) {
        return request("session/request_permission", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::readTextFile(const ReadTextFileRequest& req,
                                                        ResponseCallback callback) {
        return request("fs/read_text_file", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::writeTextFile(const WriteTextFileRequest& req,
                                                         ResponseCallback callback) {
        return request("fs/write_text_file", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::createTerminal(const CreateTerminalRequest& req,
                                                          ResponseCallback callback) {
        return request("terminal/create", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::terminalOutput(const TerminalOutputRequest& req,
                                                          ResponseCallback callback) {
        return request("terminal/output", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::releaseTerminal(const ReleaseTerminalRequest& req,
                                                           ResponseCallback callback) {
        return request("terminal/release", req.toJson(), std::move(callback));
    }
    std::future<Response>
    AgentConnection::waitForTerminalExit(const WaitForTerminalExitRequest& req,
                                         ResponseCallback callback) {
        return request("terminal/wait_for_exit", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::killTerminal(const KillTerminalRequest& req,
                                                        ResponseCallback callback) {
        return request("terminal/kill", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::createElicitation(const CreateElicitationRequest& req,
                                                             ResponseCallback callback) {
        return request("elicitation/create", req.toJson(), std::move(callback));
    }
    void AgentConnection::completeElicitation(const CompleteElicitationNotification& n) {
        notify("elicitation/complete", n.toJson());
    }

    // ---------------------------------------------------------------- v2 agent → client

    void AgentConnection::sessionUpdate(const std::string& sessionId,
                                        const v2::SessionUpdate& update) {
        sessionUpdate(v2::SessionNotification{sessionId, update, {}});
    }

    void AgentConnection::sessionUpdate(const v2::SessionNotification& notification) {
        notify("session/update", notification.toJson());
    }

    std::future<Response> AgentConnection::requestPermission(const v2::RequestPermissionRequest& req,
                                                             ResponseCallback callback,
                                                             json* rpcIdOut) {
        return request("session/request_permission", req.toJson(), std::move(callback),
                       rpcIdOut);
    }

    void AgentConnection::cancelRequest(const json& requestId) {
        notify("$/cancel_request", v2::CancelRequestNotification{requestId, {}}.toJson());
    }

    std::future<Response> AgentConnection::request(const std::string& method, json params,
                                                   ResponseCallback callback, json* idOut) {
        return endpoint_.request(method, std::move(params), std::move(callback), idOut);
    }
    void AgentConnection::notify(const std::string& method, json params) {
        endpoint_.notify(method, std::move(params));
    }

    // ---------------------------------------------------------------- client → agent

    // the router: read the requested version first, before any other params
    void AgentConnection::initializeRouted(const json& id, const json& params) {
        if (!params.is_object() || !params.contains("protocolVersion") ||
            !params["protocolVersion"].is_number_integer()) {
            endpoint_.respondError(id, ErrorCode::InvalidParams, "missing protocolVersion");
            return;
        }
        const int requested = params["protocolVersion"].get<int>();
        if (requested >= v2::kProtocolVersion) {
            v2::InitializeResponse res = v2agent_->initialize(v2::InitializeRequest::fromJson(params));
            res.protocolVersion = v2::kProtocolVersion; // the highest this side has
            version_ = 2;                               // before answering: the next request is v2
            endpoint_.respond(id, res.toJson());
        } else if (agent_) {
            InitializeResponse res = agent_->initialize(InitializeRequest::fromJson(params));
            version_ = 1;
            endpoint_.respond(id, res.toJson());
        } else {
            endpoint_.respondError(id, v2::unsupportedProtocolVersion(requested, {v2::kProtocolVersion}));
        }
    }

    void AgentConnection::onRequest(const json& id, const std::string& method, const json& params) {
        if (v2agent_) {
            if (method == "initialize") {
                initializeRouted(id, params);
                return;
            }
            if (version_ == 0) {
                endpoint_.respondError(id, ErrorCode::InvalidRequest, "not initialized");
                return;
            }
            if (version_ == 2) {
                onV2Request(id, method, params);
                return;
            }
        }
        // shortcut: a v1-only connection keeps v1's behaviour and accepts requests
        // before initialize; v2 says -32600, upgrade when a v1 host relies on it
        Agent& agent = *agent_;
        json result;
        if (method == "initialize") {
            result = agent.initialize(InitializeRequest::fromJson(params)).toJson();
        } else if (method == "authenticate") {
            result = agent.authenticate(AuthenticateRequest::fromJson(params)).toJson();
        } else if (method == "session/new") {
            result = agent.newSession(NewSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/load") {
            result = agent.loadSession(LoadSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/set_mode") {
            result = agent.setSessionMode(SetSessionModeRequest::fromJson(params)).toJson();
        } else if (method == "session/set_config_option") {
            result = agent.setSessionConfigOption(SetSessionConfigOptionRequest::fromJson(params))
                         .toJson();
        } else if (method == "session/prompt") {
            result = agent.prompt(PromptRequest::fromJson(params)).toJson();
        } else if (method == "session/list") {
            result = agent.listSessions(ListSessionsRequest::fromJson(params)).toJson();
        } else if (method == "session/delete") {
            result = agent.deleteSession(DeleteSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/resume") {
            result = agent.resumeSession(ResumeSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/close") {
            result = agent.closeSession(CloseSessionRequest::fromJson(params)).toJson();
        } else if (method == "logout") {
            result = agent.logout(LogoutRequest::fromJson(params)).toJson();
        } else {
            result = agent.extRequest(method, params);
        }
        endpoint_.respond(id, std::move(result));
    }

    void AgentConnection::onV2Request(const json& id, const std::string& method,
                                      const json& params) {
        v2::Agent& agent = *v2agent_;
        json result;
        if (method == "auth/login") {
            result = agent.login(v2::LoginAuthRequest::fromJson(params)).toJson();
        } else if (method == "auth/logout") {
            result = agent.logout(v2::LogoutAuthRequest::fromJson(params)).toJson();
        } else if (method == "session/new") {
            result = agent.newSession(v2::NewSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/resume") {
            result = agent.resumeSession(v2::ResumeSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/list") {
            result = agent.listSessions(v2::ListSessionsRequest::fromJson(params)).toJson();
        } else if (method == "session/close") {
            result = agent.closeSession(v2::CloseSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/delete") {
            result = agent.deleteSession(v2::DeleteSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/set_config_option") {
            result = agent.setSessionConfigOption(
                              v2::SetSessionConfigOptionRequest::fromJson(params))
                         .toJson();
        } else if (method == "session/prompt") {
            result = agent.prompt(v2::PromptRequest::fromJson(params)).toJson();
        } else if (method == "tool_call/cancel") {
            result = agent.cancelToolCall(v2::CancelToolCallRequest::fromJson(params)).toJson();
        } else if (method == "terminal/cancel") {
            result = agent.cancelTerminal(v2::CancelTerminalRequest::fromJson(params)).toJson();
        } else {
            result = agent.extRequest(method, params); // session/load, set_mode: gone in v2
        }
        endpoint_.respond(id, std::move(result));
    }

    void AgentConnection::onNotification(const std::string& method, const json& params) {
        if (version_ == 2 && v2agent_) {
            if (method == "session/cancel") {
                v2agent_->cancel(v2::CancelSessionNotification::fromJson(params));
            } else if (method == "$/cancel_request") {
                v2agent_->cancelRequest(v2::CancelRequestNotification::fromJson(params));
            } else {
                v2agent_->extNotification(method, params);
            }
            return;
        }
        if (!agent_) {
            return; // v2-only and not initialized: nothing to tell
        }
        if (method == "session/cancel") {
            agent_->cancel(CancelNotification::fromJson(params));
        } else {
            agent_->extNotification(method, params);
        }
    }

    void AgentConnection::onClosed() {
        if (agent_) {
            agent_->clientDisconnected();
        }
        // one object can be both agents; its two bases sit at different addresses
        if (v2agent_ && (!agent_ || dynamic_cast<void*>(v2agent_) != dynamic_cast<void*>(agent_))) {
            v2agent_->clientDisconnected();
        }
        std::lock_guard lock(doneMutex_);
        done_ = true;
        doneCv_.notify_all();
    }

} // namespace acp
