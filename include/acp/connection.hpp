#pragma once

#include "acp/client.hpp"
#include "acp/jsonrpc.hpp"
#include "acp/transport.hpp"
#include "acp/types.hpp"
#include "acp/v2/client.hpp"
#include "acp/v2/types.hpp"
#include <atomic>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace acp {

    // what handshake() offers. V1: the v1 initialize, as initialize() sends it.
    // Auto: offer v2 and fall back to a v1 initialize when the agent picks v1.
    // V2: v2 or nothing
    enum class Protocol { V1, Auto, V2 };

    struct Handshake {
        Protocol protocol = Protocol::V1;
        Implementation info;             // v2 requires name and version
        ClientCapabilities capabilities; // v1 shape; v2 sends v2::ClientCapabilities::from() of it
        json meta;
    };

    // Client-side connection to one agent: what you call on the agent. Works
    // over any Transport; spawn() is the common case of a child process.
    // Requests return futures and can also take a callback, which runs on the
    // reader thread as soon as the response arrives.
    //
    // v2: pass a v2::Client too and handshake() with Protocol::Auto or V2. Once
    // v2 is selected, the agent's traffic goes to the v2 client and you call the
    // v2 overloads below; one connection speaks one version.
    class ClientConnection : private Endpoint::Handler {
    public:
        ClientConnection(Client& client, std::unique_ptr<Transport> transport);
        ClientConnection(Client& client, v2::Client& v2client,
                         std::unique_ptr<Transport> transport);
        ~ClientConnection() override;
        ClientConnection(const ClientConnection&) = delete;
        ClientConnection& operator=(const ClientConnection&) = delete;

        // spawn `argv` and start talking to it. nullptr + error when it cannot be launched
        static std::pair<std::unique_ptr<ClientConnection>, std::string>
        spawn(Client& client, const std::vector<std::string>& argv,
              const SpawnOptions& options = {});
        static std::pair<std::unique_ptr<ClientConnection>, std::string>
        spawn(Client& client, v2::Client& v2client, const std::vector<std::string>& argv,
              const SpawnOptions& options = {});

        // negotiate the version and initialize. The response is that version's
        // InitializeResponse (check protocolVersion() to pick the parser). With Auto,
        // a v1 agent that refuses the second initialize answers
        // v2::ErrorCode::ReconnectWithV1: start over on a new connection with V1
        std::future<Response> handshake(const Handshake& handshake,
                                        ResponseCallback callback = nullptr);
        // the version a handshake selected: 1 or 2, 0 before or after a failed one
        [[nodiscard]] int protocolVersion() const {
            return version_;
        }

        // terminate the agent (when spawned) and close; pending requests fail with an error
        void stop();
        [[nodiscard]] bool isRunning() const;

        // ---- agent methods (client → agent)
        std::future<Response> initialize(const ClientCapabilities& capabilities = {},
                                         int protocolVersion = kProtocolVersion,
                                         ResponseCallback callback = nullptr);
        std::future<Response> initialize(const InitializeRequest& request,
                                         ResponseCallback callback = nullptr);
        std::future<Response> authenticate(const std::string& methodId,
                                           ResponseCallback callback = nullptr);
        std::future<Response> newSession(const std::string& cwd,
                                         const json& mcpServers = json::array(),
                                         ResponseCallback callback = nullptr);
        std::future<Response> newSession(const NewSessionRequest& request,
                                         ResponseCallback callback = nullptr);
        std::future<Response> loadSession(const std::string& sessionId, const std::string& cwd,
                                          const json& mcpServers = json::array(),
                                          ResponseCallback callback = nullptr);
        std::future<Response> loadSession(const LoadSessionRequest& request,
                                          ResponseCallback callback = nullptr);
        std::future<Response> prompt(const std::string& sessionId, const json& contentBlocks,
                                     ResponseCallback callback = nullptr);
        std::future<Response> prompt(const PromptRequest& request,
                                     ResponseCallback callback = nullptr);
        std::future<Response> setSessionMode(const std::string& sessionId,
                                             const std::string& modeId,
                                             ResponseCallback callback = nullptr);
        std::future<Response> setSessionConfigOption(const std::string& sessionId,
                                                     const std::string& configId, json value,
                                                     ResponseCallback callback = nullptr);
        std::future<Response> listSessions(const ListSessionsRequest& request = {},
                                           ResponseCallback callback = nullptr);
        std::future<Response> deleteSession(const std::string& sessionId,
                                            ResponseCallback callback = nullptr);
        std::future<Response> resumeSession(const ResumeSessionRequest& request,
                                            ResponseCallback callback = nullptr);
        std::future<Response> closeSession(const std::string& sessionId,
                                           ResponseCallback callback = nullptr);
        std::future<Response> logout(ResponseCallback callback = nullptr);
        void cancel(const std::string& sessionId);

        // answer a PermissionRequest (either version: same wire); empty optionId = cancelled
        void respondPermission(const json& rpcId, const std::string& optionId);

        // ---- v2 (client → agent). cancel, listSessions, deleteSession, closeSession
        // and respondPermission above are the same on the wire and serve both
        std::future<Response> authLogin(const std::string& methodId,
                                        ResponseCallback callback = nullptr);
        std::future<Response> authLogout(ResponseCallback callback = nullptr);
        std::future<Response> newSession(const v2::NewSessionRequest& request,
                                         ResponseCallback callback = nullptr);
        std::future<Response> resumeSession(const v2::ResumeSessionRequest& request,
                                            ResponseCallback callback = nullptr);
        // answers with the inserted message's id; the turn ends with an idle state_update
        std::future<Response> prompt(const v2::PromptRequest& request,
                                     ResponseCallback callback = nullptr);
        std::future<Response> setSessionConfigOption(const v2::SetSessionConfigOptionRequest& request,
                                                     ResponseCallback callback = nullptr);
        std::future<Response> cancelToolCall(const std::string& sessionId,
                                             const std::string& toolCallId,
                                             ResponseCallback callback = nullptr);
        std::future<Response> cancelTerminal(const std::string& sessionId,
                                             const std::string& terminalId,
                                             ResponseCallback callback = nullptr);
        // withdraw a request you sent ($/cancel_request); its id comes from request()'s idOut
        void cancelRequest(const json& requestId);

        // ---- raw JSON-RPC, for extension methods
        std::future<Response> request(const std::string& method, json params,
                                      ResponseCallback callback = nullptr,
                                      json* idOut = nullptr);
        void notify(const std::string& method, json params);
        void respond(const json& id, json result);
        void respondError(const json& id, int code, const std::string& message);

        [[nodiscard]] Endpoint& endpoint() {
            return endpoint_;
        }

    private:
        void onRequest(const json& id, const std::string& method, const json& params) override;
        void onNotification(const std::string& method, const json& params) override;
        void onClosed() override;
        void onV2Request(const json& id, const std::string& method, const json& params);
        void onV2Notification(const std::string& method, const json& params);

        Client& client_;
        v2::Client* v2client_ = nullptr;
        std::atomic<int> version_{0};
        ProcessTransport* process_ = nullptr; // set when spawned; owned by endpoint_
        Endpoint endpoint_;
    };

    // the name DearSQL and the README grew up with
    using Connection = ClientConnection;

} // namespace acp
