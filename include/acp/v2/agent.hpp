#pragma once

#include "acp/v2/types.hpp"
#include <string>

namespace acp::v2 {

    // A v2 agent: what a v2 client calls on you. Serve it with AgentConnection,
    // alone or next to a v1 acp::Agent (the client's initialize picks one). Each
    // request runs on its own thread. Throw acp::RpcError to send an error.
    //
    // Advertising capabilities.session makes the baseline required: new, list,
    // resume, close, prompt, cancel. The defaults below answer "not supported".
    class Agent {
    public:
        virtual ~Agent() = default;

        // protocolVersion in the response is set to 2 for you
        virtual InitializeResponse initialize(const InitializeRequest& request) = 0;
        virtual LoginAuthResponse login(const LoginAuthRequest&) {
            throw notSupported("auth/login");
        }
        virtual LogoutAuthResponse logout(const LogoutAuthRequest&) {
            throw notSupported("auth/logout");
        }
        virtual NewSessionResponse newSession(const NewSessionRequest& request) = 0;
        // send a state_update before returning; with replayFrom, replay the history as
        // session/update and end it with replay_complete
        virtual ResumeSessionResponse resumeSession(const ResumeSessionRequest&) {
            throw notSupported("session/resume");
        }
        virtual ListSessionsResponse listSessions(const ListSessionsRequest&) {
            throw notSupported("session/list");
        }
        virtual CloseSessionResponse closeSession(const CloseSessionRequest&) {
            throw notSupported("session/close");
        }
        virtual DeleteSessionResponse deleteSession(const DeleteSessionRequest&) {
            throw notSupported("session/delete");
        }
        virtual SetSessionConfigOptionResponse
        setSessionConfigOption(const SetSessionConfigOptionRequest&) {
            throw notSupported("session/set_config_option");
        }
        // return the inserted message's id as soon as it is inserted, run the work
        // elsewhere, and end it with an idle state_update (a failure is an idle
        // "error", never an error response here). Work in progress is no reason to
        // refuse: insert it now or later, in order
        virtual PromptResponse prompt(const PromptRequest& request) = 0;
        // end the foreground work with an idle "cancelled" state_update
        virtual void cancel(const CancelSessionNotification&) {}
        virtual CancelToolCallResponse cancelToolCall(const CancelToolCallRequest&) {
            throw notSupported("tool_call/cancel");
        }
        virtual CancelTerminalResponse cancelTerminal(const CancelTerminalRequest&) {
            throw notSupported("terminal/cancel");
        }
        // $/cancel_request from the client
        virtual void cancelRequest(const CancelRequestNotification&) {}

        virtual json extRequest(const std::string& method, const json& /*params*/) {
            throw notSupported(method);
        }
        virtual void extNotification(const std::string& /*method*/, const json& /*params*/) {}

        virtual void clientDisconnected() {}

    protected:
        static RpcError notSupported(const std::string& method) {
            return RpcError{ErrorCode::MethodNotFound, "Method not supported: " + method, json()};
        }
    };

} // namespace acp::v2
