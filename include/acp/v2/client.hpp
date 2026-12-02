#pragma once

#include "acp/v2/types.hpp"
#include <string>

namespace acp::v2 {

    // What a v2 agent calls on you. Hand it to ClientConnection next to the v1
    // acp::Client; it gets the traffic once a handshake selects v2. Process
    // lifecycle (stderr, exit) stays on the v1 Client. Same threading as v1:
    // notifications inline and in order, each request on its own thread.
    //
    // v2 has no fs/* or terminal/*: client-side tools go to the agent as MCP
    // servers. Throw acp::RpcError from any method to send a JSON-RPC error.
    class Client {
    public:
        virtual ~Client() = default;

        // the turn ends with an idle state_update, not with the prompt's response
        virtual void sessionUpdate(const SessionNotification& notification) = 0;

        // answer later through ClientConnection::respondPermission(request.rpcId, ...)
        virtual void requestPermission(const PermissionRequest& request) = 0;

        // the agent withdrew one of its requests (a permission prompt, an elicitation):
        // dismiss it and answer it as cancelled, once. Unknown or answered ids: ignore
        virtual void cancelRequest(const CancelRequestNotification&) {}

        virtual CreateElicitationResponse createElicitation(const CreateElicitationRequest&) {
            throw notSupported("elicitation/create");
        }
        virtual void completeElicitation(const CompleteElicitationNotification&) {}

        virtual json extRequest(const std::string& method, const json& /*params*/) {
            throw notSupported(method);
        }
        virtual void extNotification(const std::string& /*method*/, const json& /*params*/) {}

    protected:
        static RpcError notSupported(const std::string& method) {
            return RpcError{ErrorCode::MethodNotFound, "Method not supported: " + method, json()};
        }
    };

} // namespace acp::v2
