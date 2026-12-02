// Version negotiation and the v2 lifecycle, client and agent in one process over
// pipePair(): v2 picked by a dual agent, fallback to a v1-only agent (keeping
// auth.terminal), a v1 agent refusing the second initialize, the default
// staying on v1, a v2-only agent refusing v1, an answer above the offer, and
// one v2 session end to end (prompt ack + state updates, permission with a
// command subject, a withdrawn permission, cancel, resume with replay, config
// options). Given the echo agent's path, the fallback runs against a child too.
#include <acp/agent.hpp>
#include <acp/connection.hpp>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace v2 = acp::v2;
using acp::json;

namespace {
    // ---------------------------------------------------------------- agents

    class V1Agent : public acp::Agent {
    public:
        acp::AgentConnection* conn = nullptr;
        bool rejectRepeat = false;
        int answer = 0; // non-zero: the version to claim, whatever was asked
        std::optional<acp::RpcError> refuseOffer; // thrown at a version-2 initialize
        std::mutex mutex;
        std::vector<acp::InitializeRequest> inits;

        acp::InitializeResponse initialize(const acp::InitializeRequest& req) override {
            std::lock_guard lock(mutex);
            if (refuseOffer && req.protocolVersion >= 2) {
                throw *refuseOffer;
            }
            if (rejectRepeat && !inits.empty()) {
                throw acp::RpcError{acp::ErrorCode::InvalidRequest, "already initialized", json()};
            }
            inits.push_back(req);
            acp::InitializeResponse res;
            res.protocolVersion = answer ? answer : std::min(req.protocolVersion, acp::kProtocolVersion);
            res.agentInfo.name = "v1-agent";
            return res;
        }
        acp::NewSessionResponse newSession(const acp::NewSessionRequest&) override {
            acp::NewSessionResponse res;
            res.sessionId = "s1";
            return res;
        }
        acp::PromptResponse prompt(const acp::PromptRequest& req) override {
            for (const auto& b : req.prompt) {
                conn->sessionUpdate(req.sessionId,
                                    acp::SessionUpdate::agentMessageChunk(acp::contentBlockText(b)));
            }
            acp::PromptResponse res;
            res.stopReason = "end_turn";
            return res;
        }
    };

    class V2Agent : public v2::Agent {
    public:
        acp::AgentConnection* conn = nullptr;
        std::atomic<int> inits{0};
        std::atomic<bool> sawAuthTerminal{false};
        std::atomic<bool> cancelled{false};
        std::atomic<int> messages{0};
        std::mutex mutex;
        std::vector<std::thread> workers;

        ~V2Agent() override {
            for (auto& t : workers) {
                t.join();
            }
        }

        v2::InitializeResponse initialize(const v2::InitializeRequest& req) override {
            ++inits;
            sawAuthTerminal = req.capabilities.authTerminal;
            assert(req.info.name == "test-client" && !req.info.version.empty());
            v2::InitializeResponse res;
            res.info = {"v2-agent", "", "1.0", {}};
            res.capabilities.session = true;
            res.capabilities.mcpHttp = true;
            return res;
        }
        v2::NewSessionResponse newSession(const v2::NewSessionRequest& req) override {
            assert(req.cwd == "/work");
            v2::NewSessionResponse res;
            res.sessionId = "s2";
            res.configOptions = {fast(false)};
            return res;
        }
        v2::ResumeSessionResponse resumeSession(const v2::ResumeSessionRequest& req) override {
            conn->sessionUpdate(req.sessionId, v2::SessionUpdate::idle("end_turn"));
            if (req.replayFrom.is_object()) {
                conn->sessionUpdate(req.sessionId,
                                    v2::SessionUpdate::userMessage("m1", json::array({acp::textBlock("hello")})));
                conn->sessionUpdate(req.sessionId,
                                    v2::SessionUpdate::agentMessage("m2", json::array({acp::textBlock("hi")})));
                conn->sessionUpdate(req.sessionId, v2::SessionUpdate::replayComplete());
            }
            v2::ResumeSessionResponse res;
            res.configOptions = {fast(false)};
            return res;
        }
        v2::SetSessionConfigOptionResponse
        setSessionConfigOption(const v2::SetSessionConfigOptionRequest& req) override {
            assert(req.configId == "fast" && req.type == "boolean");
            return {{fast(req.value.get<bool>())}, {}};
        }
        // ack at insertion; the turn runs on a worker and ends with an idle state
        v2::PromptResponse prompt(const v2::PromptRequest& req) override {
            std::string text;
            for (const auto& b : req.prompt) {
                text += acp::contentBlockText(b);
            }
            const std::string userId = "u" + std::to_string(++messages);
            const std::string sid = req.sessionId;
            cancelled = false;
            std::lock_guard lock(mutex);
            workers.emplace_back([this, sid, text, userId] { run(sid, text, userId); });
            return {userId, {}};
        }
        void cancel(const v2::CancelSessionNotification& n) override {
            assert(n.sessionId == "s2");
            cancelled = true;
        }

    private:
        static v2::ConfigOption fast(bool on) {
            v2::ConfigOption o;
            o.configId = "fast";
            o.name = "Fast";
            o.type = "boolean";
            o.currentValue = on;
            return o;
        }
        v2::RequestPermissionRequest commandPermission(const std::string& sid) {
            v2::RequestPermissionRequest ask;
            ask.sessionId = sid;
            ask.title = "Run make";
            ask.subjectType = "command";
            ask.command = "make";
            ask.cwd = "/work";
            ask.options = {{"allow", "Allow", "allow_once", {}}, {"deny", "Deny", "reject_once", {}}};
            return ask;
        }
        void say(const std::string& sid, const std::string& text) {
            conn->sessionUpdate(sid, v2::SessionUpdate::agentMessageChunk("a" + std::to_string(messages), text));
        }
        void run(const std::string& sid, const std::string& text, const std::string& userId) {
            conn->sessionUpdate(sid, v2::SessionUpdate::userMessage(userId, json::array({acp::textBlock(text)})));
            conn->sessionUpdate(sid, v2::SessionUpdate::running());
            if (text == "slow") {
                for (int i = 0; i < 200 && !cancelled; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                conn->sessionUpdate(sid, v2::SessionUpdate::idle(cancelled ? "cancelled" : "end_turn"));
                return;
            }
            if (text == "ask") {
                conn->sessionUpdate(sid, v2::SessionUpdate::requiresAction());
                const auto answer = v2::RequestPermissionResponse::fromJson(
                    conn->requestPermission(commandPermission(sid)).get().result);
                conn->sessionUpdate(sid, v2::SessionUpdate::running());
                say(sid, answer.optionId);
            } else if (text == "withdraw") {
                json rpcId;
                auto pending = conn->requestPermission(commandPermission(sid), nullptr, &rpcId);
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                conn->cancelRequest(rpcId); // the client dismisses and answers cancelled
                say(sid, v2::RequestPermissionResponse::fromJson(pending.get().result).outcome);
            } else if (text == "fail") {
                conn->sessionUpdate(sid, v2::SessionUpdate::idleError({-32603, "boom", json()}));
                return;
            } else {
                say(sid, text);
            }
            conn->sessionUpdate(sid, v2::SessionUpdate::idle("end_turn"));
        }
    };

    // one object serving both versions
    struct BothAgent : acp::Agent, v2::Agent {
        std::atomic<int> disconnects{0};
        acp::InitializeResponse initialize(const acp::InitializeRequest&) override {
            acp::InitializeResponse r;
            r.protocolVersion = 1;
            return r;
        }
        v2::InitializeResponse initialize(const v2::InitializeRequest&) override {
            return {};
        }
        acp::NewSessionResponse newSession(const acp::NewSessionRequest&) override {
            return {};
        }
        v2::NewSessionResponse newSession(const v2::NewSessionRequest&) override {
            return {};
        }
        acp::PromptResponse prompt(const acp::PromptRequest&) override {
            return {};
        }
        v2::PromptResponse prompt(const v2::PromptRequest&) override {
            return {};
        }
        void clientDisconnected() override {
            ++disconnects;
        }
    };

    // ---------------------------------------------------------------- client

    class TestClient : public acp::Client, public v2::Client {
    public:
        acp::ClientConnection* conn = nullptr;
        std::atomic<bool> holdPermissions{false};
        std::mutex mutex;
        std::condition_variable cv;
        std::string v1Text;
        std::vector<v2::SessionUpdate> updates;
        json heldPermission;
        std::atomic<int> withdrawn{0};

        void sessionUpdate(const acp::SessionNotification& n) override {
            std::lock_guard lock(mutex);
            v1Text += n.update.text;
        }
        void requestPermission(const acp::PermissionRequest& req) override {
            conn->respondPermission(req.rpcId, req.options.front().optionId);
        }

        void sessionUpdate(const v2::SessionNotification& n) override {
            assert(n.sessionId == "s2");
            std::lock_guard lock(mutex);
            updates.push_back(n.update);
            cv.notify_all();
        }
        void requestPermission(const v2::PermissionRequest& req) override {
            assert(req.subjectType == "command" && req.command == "make" && req.cwd == "/work");
            assert(req.title == "Run make" && req.options.size() == 2);
            if (holdPermissions) {
                std::lock_guard lock(mutex);
                heldPermission = req.rpcId;
                return;
            }
            conn->respondPermission(req.rpcId, req.options.front().optionId);
        }
        void cancelRequest(const v2::CancelRequestNotification& n) override {
            std::lock_guard lock(mutex);
            if (!heldPermission.is_null() && n.requestId == heldPermission) {
                ++withdrawn;
                conn->respondPermission(std::exchange(heldPermission, json()), ""); // cancelled
            }
        }

        // updates up to and including the next idle state; returns them and clears
        std::vector<v2::SessionUpdate> waitIdle() {
            std::unique_lock lock(mutex);
            const bool ok = cv.wait_for(lock, std::chrono::seconds(5), [this] {
                for (const auto& u : updates) {
                    if (u.kind == v2::SessionUpdate::Kind::StateUpdate && u.state == "idle") {
                        return true;
                    }
                }
                return false;
            });
            assert(ok);
            std::vector<v2::SessionUpdate> out;
            while (!updates.empty()) {
                out.push_back(updates.front());
                updates.erase(updates.begin());
                if (out.back().kind == v2::SessionUpdate::Kind::StateUpdate && out.back().state == "idle") {
                    break;
                }
            }
            return out;
        }
        std::string takeV1() {
            std::lock_guard lock(mutex);
            return std::exchange(v1Text, "");
        }
    };

    std::string textOf(const std::vector<v2::SessionUpdate>& us) {
        std::string out;
        for (const auto& u : us) {
            if (u.kind == v2::SessionUpdate::Kind::AgentMessageChunk) {
                out += u.text;
            }
        }
        return out;
    }

    acp::Handshake handshakeWith(acp::Protocol p) {
        acp::Handshake hs;
        hs.protocol = p;
        hs.info = {"test-client", "", "0.1", {}};
        hs.capabilities.authTerminal = true;
        return hs;
    }

    // ---------------------------------------------------------------- cases

    void v2Session() {
        auto [agentSide, clientSide] = acp::pipePair();
        V1Agent a1;
        V2Agent a2;
        TestClient client;
        acp::AgentConnection agentConn(a1, a2, std::move(agentSide));
        a1.conn = &agentConn;
        a2.conn = &agentConn;
        acp::ClientConnection conn(client, client, std::move(clientSide));
        client.conn = &conn;

        // nothing but initialize before initialize
        const auto early = conn.request("session/list", json::object()).get();
        assert(!early.ok() && early.error->code == acp::ErrorCode::InvalidRequest);

        const auto init = conn.handshake(handshakeWith(acp::Protocol::Auto)).get();
        assert(init.ok() && conn.protocolVersion() == 2 && agentConn.protocolVersion() == 2);
        assert(a2.inits == 1 && a2.sawAuthTerminal && a1.inits.empty());
        const auto initRes = v2::InitializeResponse::fromJson(init.result);
        assert(initRes.protocolVersion == 2 && initRes.capabilities.session && initRes.capabilities.mcpHttp);

        v2::NewSessionRequest newReq;
        newReq.cwd = "/work";
        const auto session = v2::NewSessionResponse::fromJson(conn.newSession(newReq).get().result);
        assert(session.sessionId == "s2" && session.configOptions[0].configId == "fast");

        // the response acknowledges insertion; the end is an idle state_update
        const auto ack = conn.prompt(v2::PromptRequest{"s2", json::array({acp::textBlock("hello")}), "", {}}).get();
        assert(ack.ok());
        const std::string messageId = v2::PromptResponse::fromJson(ack.result).messageId;
        assert(!messageId.empty());
        auto turn = client.waitIdle();
        assert(turn.front().kind == v2::SessionUpdate::Kind::UserMessage && turn.front().messageId == messageId);
        assert(turn[1].state == "running" && turn.back().stopReason == "end_turn");
        assert(textOf(turn) == "hello");

        // permission with a command subject
        conn.prompt(v2::PromptRequest{"s2", json::array({acp::textBlock("ask")}), "", {}}).get();
        turn = client.waitIdle();
        assert(turn[2].state == "requires_action" && textOf(turn) == "allow");

        // the agent withdraws its permission request; the client answers it cancelled
        client.holdPermissions = true;
        conn.prompt(v2::PromptRequest{"s2", json::array({acp::textBlock("withdraw")}), "", {}}).get();
        turn = client.waitIdle();
        assert(client.withdrawn == 1 && textOf(turn) == "cancelled");
        client.holdPermissions = false;

        // a failure after insertion is an idle "error", not an error response
        assert(conn.prompt(v2::PromptRequest{"s2", json::array({acp::textBlock("fail")}), "", {}}).get().ok());
        turn = client.waitIdle();
        assert(turn.back().stopReason == "error" && turn.back().error->message == "boom");

        // cancel ends the foreground work with an idle "cancelled"
        conn.prompt(v2::PromptRequest{"s2", json::array({acp::textBlock("slow")}), "", {}}).get();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        conn.cancel("s2");
        assert(client.waitIdle().back().stopReason == "cancelled");

        // resume with replay: state first, history, then replay_complete
        v2::ResumeSessionRequest resume;
        resume.sessionId = "s2";
        resume.cwd = "/work";
        resume.replayFrom = v2::replayFromStart();
        const auto resumed = conn.resumeSession(resume).get();
        assert(resumed.ok() && v2::ResumeSessionResponse::fromJson(resumed.result).configOptions.size() == 1);
        {
            std::lock_guard lock(client.mutex);
            using K = v2::SessionUpdate::Kind;
            assert(client.updates.size() == 4);
            assert(client.updates[0].state == "idle" && client.updates[1].kind == K::UserMessage);
            assert(client.updates[2].text == "hi" && client.updates[3].kind == K::ReplayComplete);
            client.updates.clear();
        }

        v2::SetSessionConfigOptionRequest flag{"s2", "fast", "", true, {}};
        const auto set = v2::SetSessionConfigOptionResponse::fromJson(conn.setSessionConfigOption(flag).get().result);
        assert(set.configOptions[0].currentValue == true);

        // v1 methods are gone, and optional v2 ones say so
        const auto load = conn.loadSession("s2", "/work").get();
        assert(!load.ok() && load.error->code == acp::ErrorCode::MethodNotFound);
        const auto login = conn.authLogin("oauth").get();
        assert(!login.ok() && login.error->code == acp::ErrorCode::MethodNotFound);

        conn.stop();
        agentConn.close();
        std::puts("v2 session: ok");
    }

    void fallbackToV1() {
        auto [agentSide, clientSide] = acp::pipePair();
        V1Agent a1;
        TestClient client;
        acp::AgentConnection agentConn(a1, std::move(agentSide));
        a1.conn = &agentConn;
        acp::ClientConnection conn(client, client, std::move(clientSide));
        client.conn = &conn;

        const auto init = conn.handshake(handshakeWith(acp::Protocol::Auto)).get();
        assert(init.ok() && conn.protocolVersion() == 1);
        assert(acp::InitializeResponse::fromJson(init.result).protocolVersion == 1);
        // the v2 offer, then a v1 initialize that still carries auth.terminal
        assert(a1.inits.size() == 2 && a1.inits[0].protocolVersion == 2);
        assert(!a1.inits[0].clientCapabilities.authTerminal); // lost in the v2 shape
        assert(a1.inits[1].protocolVersion == 1 && a1.inits[1].clientCapabilities.authTerminal);
        assert(a1.inits[1].clientInfo.name == "test-client");

        conn.newSession("/work").get();
        const auto turn = conn.prompt("s1", json::array({acp::textBlock("v1 still")})).get();
        assert(acp::PromptResponse::fromJson(turn.result).stopReason == "end_turn");
        assert(client.takeV1() == "v1 still");
        conn.stop();
        agentConn.close();
        std::puts("fallback to v1: ok");
    }

    // the v2 offer answered with an error rather than a v1 pick
    void offerRefused() {
        const auto run = [](acp::RpcError refusal, bool expectV1) {
            auto [agentSide, clientSide] = acp::pipePair();
            V1Agent a1;
            a1.refuseOffer = refusal;
            TestClient client;
            acp::AgentConnection agentConn(a1, std::move(agentSide));
            acp::ClientConnection conn(client, client, std::move(clientSide));
            const auto init = conn.handshake(handshakeWith(acp::Protocol::Auto)).get();
            if (expectV1) {
                assert(init.ok() && conn.protocolVersion() == 1);
                assert(a1.inits.size() == 1 && a1.inits[0].clientCapabilities.authTerminal);
            } else {
                assert(!init.ok() && init.error->code == refusal.code && conn.protocolVersion() == 0);
                assert(a1.inits.empty());
            }
            conn.stop();
            agentConn.close();
        };
        // a strict v1 agent that cannot read v2 params
        run({acp::ErrorCode::InvalidParams, "bad params", json()}, true);
        // -32022 that lists v1, or lists nothing
        run(v2::unsupportedProtocolVersion(2, {1}), true);
        run({v2::ErrorCode::UnsupportedProtocolVersion, "unsupported", json()}, true);
        // -32022 without v1: nothing to fall back to
        run(v2::unsupportedProtocolVersion(2, {3}), false);
        std::puts("offer refused: ok");
    }

    void v1RefusesRepeat() {
        auto [agentSide, clientSide] = acp::pipePair();
        V1Agent a1;
        a1.rejectRepeat = true;
        TestClient client;
        acp::AgentConnection agentConn(a1, std::move(agentSide));
        acp::ClientConnection conn(client, client, std::move(clientSide));
        const auto init = conn.handshake(handshakeWith(acp::Protocol::Auto)).get();
        assert(!init.ok() && init.error->code == v2::ErrorCode::ReconnectWithV1);
        assert(conn.protocolVersion() == 0);
        conn.stop();
        agentConn.close();
        std::puts("v1 refusing a repeat: ok");
    }

    void defaultStaysV1() {
        auto [agentSide, clientSide] = acp::pipePair();
        V1Agent a1;
        V2Agent a2;
        TestClient client;
        acp::AgentConnection agentConn(a1, a2, std::move(agentSide));
        a1.conn = &agentConn;
        acp::ClientConnection conn(client, client, std::move(clientSide));
        client.conn = &conn;
        const auto init = conn.handshake(handshakeWith(acp::Protocol::V1)).get(); // the default
        assert(init.ok() && conn.protocolVersion() == 1 && agentConn.protocolVersion() == 1);
        assert(a2.inits == 0 && a1.inits.size() == 1 && a1.inits[0].clientCapabilities.authTerminal);
        assert(acp::Handshake{}.protocol == acp::Protocol::V1);
        conn.newSession("/work").get();
        conn.prompt("s1", json::array({acp::textBlock("plain v1")})).get();
        assert(client.takeV1() == "plain v1");
        conn.stop();
        agentConn.close();
        std::puts("default stays v1: ok");
    }

    void v2OnlyRefusesV1() {
        auto [agentSide, clientSide] = acp::pipePair();
        V2Agent a2;
        TestClient client;
        acp::AgentConnection agentConn(a2, std::move(agentSide));
        acp::ClientConnection conn(client, std::move(clientSide)); // a plain v1 client
        const auto init = conn.initialize().get();
        assert(!init.ok() && init.error->code == v2::ErrorCode::UnsupportedProtocolVersion);
        assert(init.error->data["requested"] == 1 && init.error->data["supported"] == json::array({2}));
        assert(a2.inits == 0 && agentConn.protocolVersion() == 0);
        conn.stop();
        agentConn.close();
        std::puts("v2-only refusing v1: ok");
    }

    void answersOutsideTheOffer() {
        // above the offer
        {
            auto [agentSide, clientSide] = acp::pipePair();
            V1Agent a1;
            a1.answer = 3;
            TestClient client;
            acp::AgentConnection agentConn(a1, std::move(agentSide));
            acp::ClientConnection conn(client, client, std::move(clientSide));
            const auto init = conn.handshake(handshakeWith(acp::Protocol::Auto)).get();
            assert(!init.ok() && init.error->code == acp::ErrorCode::InvalidRequest);
            assert(init.error->data["selected"] == 3 && conn.protocolVersion() == 0);
            conn.stop();
            agentConn.close();
        }
        // V2 only: no fallback when the agent picks v1
        {
            auto [agentSide, clientSide] = acp::pipePair();
            V1Agent a1;
            TestClient client;
            acp::AgentConnection agentConn(a1, std::move(agentSide));
            acp::ClientConnection conn(client, client, std::move(clientSide));
            const auto init = conn.handshake(handshakeWith(acp::Protocol::V2)).get();
            assert(!init.ok() && conn.protocolVersion() == 0 && a1.inits.size() == 1);
            conn.stop();
            agentConn.close();
        }
        std::puts("answers outside the offer: ok");
    }

    void oneObjectBothVersions() {
        auto [agentSide, clientSide] = acp::pipePair();
        BothAgent both;
        TestClient client;
        {
            acp::AgentConnection agentConn(both, static_cast<v2::Agent&>(both), std::move(agentSide));
            acp::ClientConnection conn(client, client, std::move(clientSide));
            assert(conn.handshake(handshakeWith(acp::Protocol::Auto)).get().ok());
            assert(conn.protocolVersion() == 2);
            conn.stop();
            for (int i = 0; i < 100 && both.disconnects == 0; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            agentConn.close();
        }
        assert(both.disconnects == 1); // once, not once per base
        std::puts("one object, both versions: ok");
    }

    void childProcess(const char* echoAgent) {
        TestClient client;
        auto [conn, err] = acp::ClientConnection::spawn(client, client, {echoAgent});
        assert(conn && err.empty());
        client.conn = conn.get();
        const auto init = conn->handshake(handshakeWith(acp::Protocol::Auto)).get();
        assert(init.ok() && conn->protocolVersion() == 1);
        const auto sid = acp::NewSessionResponse::fromJson(conn->newSession("/work").get().result).sessionId;
        conn->prompt(sid, json::array({acp::textBlock("over a pipe")})).get();
        assert(client.takeV1() == "over a pipe ");
        conn->stop();
        std::puts("child process fallback: ok");
    }
} // namespace

int main(int argc, char** argv) {
    v2Session();
    fallbackToV1();
    offerRefused();
    v1RefusesRepeat();
    defaultStaysV1();
    v2OnlyRefusesV1();
    answersOutsideTheOffer();
    oneObjectBothVersions();
    if (argc > 1) {
        childProcess(argv[1]);
    }
    std::puts("PASS");
    return 0;
}
