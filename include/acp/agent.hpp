#pragma once

#include "acp/jsonrpc.hpp"
#include "acp/transport.hpp"
#include "acp/types.hpp"
#include "acp/v2/agent.hpp"
#include <atomic>
#include <future>
#include <memory>
#include <string>

namespace acp {

    // The agent side of the protocol: what the client calls on you. Implement
    // this and serve it with AgentConnection. Each request runs on its own
    // thread, so a long prompt() does not block the session/cancel notification
    // that interrupts it. Throw acp::RpcError to send a JSON-RPC error.
    //
    // Optional methods default to "method not supported"; advertise the ones
    // you implement in the capabilities you return from initialize().
    class Agent {
    public:
        virtual ~Agent() = default;

        virtual InitializeResponse initialize(const InitializeRequest& request) = 0;
        virtual AuthenticateResponse authenticate(const AuthenticateRequest&) {
            throw notSupported("authenticate");
        }
        virtual NewSessionResponse newSession(const NewSessionRequest& request) = 0;
        virtual LoadSessionResponse loadSession(const LoadSessionRequest&) {
            throw notSupported("session/load");
        }
        virtual SetSessionModeResponse setSessionMode(const SetSessionModeRequest&) {
            throw notSupported("session/set_mode");
        }
        virtual SetSessionConfigOptionResponse
        setSessionConfigOption(const SetSessionConfigOptionRequest&) {
            throw notSupported("session/set_config_option");
        }
        // stream output through AgentConnection::sessionUpdate while this runs
        virtual PromptResponse prompt(const PromptRequest& request) = 0;
        virtual void cancel(const CancelNotification&) {}
        virtual ListSessionsResponse listSessions(const ListSessionsRequest&) {
            throw notSupported("session/list");
        }
        virtual DeleteSessionResponse deleteSession(const DeleteSessionRequest&) {
            throw notSupported("session/delete");
        }
        virtual ResumeSessionResponse resumeSession(const ResumeSessionRequest&) {
            throw notSupported("session/resume");
        }
        virtual CloseSessionResponse closeSession(const CloseSessionRequest&) {
            throw notSupported("session/close");
        }
        virtual LogoutResponse logout(const LogoutRequest&) {
            throw notSupported("logout");
        }

        // extension methods (`_` prefixed by convention)
        virtual json extRequest(const std::string& method, const json& /*params*/) {
            throw notSupported(method);
        }
        virtual void extNotification(const std::string& /*method*/, const json& /*params*/) {}

        // the client went away
        virtual void clientDisconnected() {}

    protected:
        static RpcError notSupported(const std::string& method) {
            return RpcError{ErrorCode::MethodNotFound, "Method not supported: " + method, json()};
        }
    };

    // Serves an Agent over a transport and is what the agent uses to call back
    // into the client. An agent binary typically does
    //   acp::AgentConnection conn(agent, acp::stdioTransport());
    //   conn.run();
    //
    // v2: serve a v2::Agent alone (a v1 initialize gets -32022) or next to a v1
    // Agent. The client's initialize picks one: protocolVersion 2 or more → v2,
    // anything lower → v1. Later traffic goes to the picked one only, and
    // nothing but initialize is accepted before that.
    class AgentConnection : private Endpoint::Handler {
    public:
        AgentConnection(Agent& agent, std::unique_ptr<Transport> transport);
        AgentConnection(v2::Agent& agent, std::unique_ptr<Transport> transport);
        AgentConnection(Agent& v1, v2::Agent& v2, std::unique_ptr<Transport> transport);
        ~AgentConnection() override;
        AgentConnection(const AgentConnection&) = delete;
        AgentConnection& operator=(const AgentConnection&) = delete;

        // block until the client closes the connection or close() is called
        void run();
        void close();
        [[nodiscard]] bool isOpen() const;
        // the version the client's initialize selected: 1 or 2; 0 before
        [[nodiscard]] int protocolVersion() const {
            return version_;
        }

        // ---- client methods (agent → client)
        void sessionUpdate(const std::string& sessionId, const SessionUpdate& update);
        void sessionUpdate(const SessionNotification& notification);
        std::future<Response> requestPermission(const RequestPermissionRequest& request,
                                                ResponseCallback callback = nullptr);
        std::future<Response> readTextFile(const ReadTextFileRequest& request,
                                           ResponseCallback callback = nullptr);
        std::future<Response> writeTextFile(const WriteTextFileRequest& request,
                                            ResponseCallback callback = nullptr);
        std::future<Response> createTerminal(const CreateTerminalRequest& request,
                                             ResponseCallback callback = nullptr);
        std::future<Response> terminalOutput(const TerminalOutputRequest& request,
                                             ResponseCallback callback = nullptr);
        std::future<Response> releaseTerminal(const ReleaseTerminalRequest& request,
                                              ResponseCallback callback = nullptr);
        std::future<Response> waitForTerminalExit(const WaitForTerminalExitRequest& request,
                                                  ResponseCallback callback = nullptr);
        std::future<Response> killTerminal(const KillTerminalRequest& request,
                                           ResponseCallback callback = nullptr);
        std::future<Response> createElicitation(const CreateElicitationRequest& request,
                                                ResponseCallback callback = nullptr);
        void completeElicitation(const CompleteElicitationNotification& notification);

        // ---- v2 (agent → client); elicitation above is the same on the wire
        void sessionUpdate(const std::string& sessionId, const v2::SessionUpdate& update);
        void sessionUpdate(const v2::SessionNotification& notification);
        // rpcIdOut: the request's id, to withdraw it with cancelRequest()
        std::future<Response> requestPermission(const v2::RequestPermissionRequest& request,
                                                ResponseCallback callback = nullptr,
                                                json* rpcIdOut = nullptr);
        // $/cancel_request: withdraw a request you sent; the client answers it cancelled
        void cancelRequest(const json& requestId);

        // ---- raw JSON-RPC, for extension methods
        std::future<Response> request(const std::string& method, json params,
                                      ResponseCallback callback = nullptr,
                                      json* idOut = nullptr);
        void notify(const std::string& method, json params);

        [[nodiscard]] Endpoint& endpoint() {
            return endpoint_;
        }

    private:
        void onRequest(const json& id, const std::string& method, const json& params) override;
        void onNotification(const std::string& method, const json& params) override;
        void onClosed() override;
        void initializeRouted(const json& id, const json& params);
        void onV2Request(const json& id, const std::string& method, const json& params);

        Agent* agent_ = nullptr; // v1
        v2::Agent* v2agent_ = nullptr;
        std::atomic<int> version_{0};
        Endpoint endpoint_;
        std::mutex doneMutex_;
        std::condition_variable doneCv_;
        bool done_ = false;
    };

} // namespace acp
