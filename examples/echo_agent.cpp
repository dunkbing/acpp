// Minimal ACP agent: echoes each prompt back word by word, honours cancel, and
// asks permission before "writing" anything. Speaks the protocol on stdio, so
// any ACP client can drive it:
//   acp-chat ./acp-echo-agent
#include <acp/agent.hpp>

#include <atomic>
#include <chrono>
#include <sstream>
#include <thread>

namespace {
    class EchoAgent : public acp::Agent {
    public:
        acp::AgentConnection* conn = nullptr;

        acp::InitializeResponse initialize(const acp::InitializeRequest& req) override {
            acp::InitializeResponse res;
            res.protocolVersion = req.protocolVersion;
            res.agentInfo.name = "acp-echo-agent";
            res.agentInfo.version = "0.1";
            return res;
        }

        acp::NewSessionResponse newSession(const acp::NewSessionRequest&) override {
            acp::NewSessionResponse res;
            res.sessionId = "echo-" + std::to_string(++sessions_);
            return res;
        }

        acp::PromptResponse prompt(const acp::PromptRequest& req) override {
            cancelled_ = false;
            std::string text;
            for (const auto& block : req.prompt) {
                text += acp::contentBlockText(block);
            }
            if (text.rfind("write ", 0) == 0) {
                acp::RequestPermissionRequest ask;
                ask.sessionId = req.sessionId;
                ask.toolCall.id = "write-1";
                ask.toolCall.title = "Write " + text.substr(6);
                ask.toolCall.kind = "edit";
                ask.options = {{"allow", "Allow", "allow_once"}, {"deny", "Deny", "reject_once"}};
                const auto answer = acp::RequestPermissionResponse::fromJson(
                    conn->requestPermission(ask).get().result);
                if (answer.outcome != "selected" || answer.optionId != "allow") {
                    text = "not allowed";
                }
            }
            std::istringstream words(text);
            std::string word;
            while (words >> word) {
                if (cancelled_) {
                    acp::PromptResponse res;
                    res.stopReason = "cancelled";
                    return res;
                }
                conn->sessionUpdate(req.sessionId,
                                    acp::SessionUpdate::agentMessageChunk(word + " "));
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            acp::PromptResponse res;
            res.stopReason = "end_turn";
            return res;
        }

        void cancel(const acp::CancelNotification&) override {
            cancelled_ = true;
        }

    private:
        int sessions_ = 0;
        std::atomic<bool> cancelled_{false};
    };
} // namespace

int main() {
    EchoAgent agent;
    acp::AgentConnection conn(agent, acp::stdioTransport());
    agent.conn = &conn;
    conn.run();
    return 0;
}
