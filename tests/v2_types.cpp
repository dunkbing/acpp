// v2 types against the vendored schema (tests/schema/v2/schema.json): wire samples
// must validate, parse and serialize back unchanged, and builder output must
// validate. No framework: asserts only. The checker is a small subset of JSON
// Schema (ref, type, const, enum, required, properties, items, allOf, anyOf,
// oneOf, not, if/then, minItems, minLength), plus one rule the schema does not
// state: an object key no evaluated schema declares is an error, so a v1 name
// (id, group, clientCapabilities) leaking into v2 output fails.
#include <acp/v2/types.hpp>

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <set>
#include <string>

using namespace acp::v2;

namespace {
    class Checker {
    public:
        explicit Checker(const json& schema) : defs_(schema.at("$defs")) {}

        // empty when `value` is a valid `def`, else the first problem
        std::string check(const json& value, const std::string& def) {
            std::string err;
            std::set<std::string> seen;
            if (!eval(value, defs_.at(def), def, true, seen, err)) {
                return err.empty() ? def + ": invalid" : err;
            }
            return "";
        }

    private:
        static bool typeMatches(const json& v, const std::string& t) {
            if (t == "object")
                return v.is_object();
            if (t == "array")
                return v.is_array();
            if (t == "string")
                return v.is_string();
            if (t == "integer")
                return v.is_number_integer();
            if (t == "number")
                return v.is_number();
            if (t == "boolean")
                return v.is_boolean();
            if (t == "null")
                return v.is_null();
            return false;
        }

        // strict: this value is checked on its own, so its unknown keys are errors;
        // branches of the same value (allOf/anyOf) report what they evaluated instead
        bool eval(const json& v, const json& s, const std::string& path, bool strict,
                  std::set<std::string>& seen, std::string& err) {
            if (s.is_boolean()) {
                return s.get<bool>();
            }
            // a schema with no constraints ({} plus annotations, e.g. rawInput) takes anything
            bool constrained = false;
            for (const char* k : {"$ref", "type", "const", "enum", "required", "properties",
                                  "items", "allOf", "anyOf", "oneOf", "not", "if",
                                  "additionalProperties", "unevaluatedProperties", "propertyNames"}) {
                constrained = constrained || s.contains(k);
            }
            if (!constrained) {
                if (v.is_object()) {
                    for (const auto& [key, _] : v.items()) {
                        seen.insert(key);
                    }
                }
                return true;
            }
            if (s.contains("$ref")) {
                const std::string ref = s["$ref"];
                if (!eval(v, defs_.at(ref.substr(ref.rfind('/') + 1)), path, false, seen, err)) {
                    return false;
                }
            }
            if (s.contains("type")) {
                bool ok = false;
                for (const auto& t : s["type"].is_array() ? s["type"] : json::array({s["type"]})) {
                    ok = ok || typeMatches(v, t);
                }
                if (!ok) {
                    err = path + ": expected type " + s["type"].dump() + ", got " + v.dump();
                    return false;
                }
            }
            if (s.contains("const") && v != s["const"]) {
                err = path + ": expected " + s["const"].dump() + ", got " + v.dump();
                return false;
            }
            if (s.contains("enum") &&
                std::find(s["enum"].begin(), s["enum"].end(), v) == s["enum"].end()) {
                err = path + ": " + v.dump() + " not in enum";
                return false;
            }
            if (s.contains("minItems") && v.is_array() && v.size() < s["minItems"].get<size_t>()) {
                err = path + ": too few items";
                return false;
            }
            if (s.contains("minLength") && v.is_string() &&
                v.get<std::string>().size() < s["minLength"].get<size_t>()) {
                err = path + ": too short";
                return false;
            }
            if (v.is_object()) {
                for (const auto& key : s.value("required", json::array())) {
                    if (!v.contains(key.get<std::string>())) {
                        err = path + ": missing " + key.get<std::string>();
                        return false;
                    }
                }
                if (s.contains("properties")) {
                    for (const auto& [key, sub] : s["properties"].items()) {
                        if (!v.contains(key)) {
                            continue;
                        }
                        seen.insert(key);
                        std::set<std::string> inner;
                        if (!eval(v[key], sub, path + "." + key, true, inner, err)) {
                            return false;
                        }
                    }
                }
                if (s.contains("propertyNames")) {
                    for (const auto& [key, _] : v.items()) {
                        std::set<std::string> inner;
                        if (!eval(json(key), s["propertyNames"], path + " key " + key, false,
                                  inner, err)) {
                            return false;
                        }
                    }
                }
                const auto open = [&](const char* k) {
                    return s.contains(k) && !(s[k].is_boolean() && !s[k].get<bool>());
                };
                if (open("additionalProperties") || open("unevaluatedProperties")) {
                    for (const auto& [key, _] : v.items()) {
                        seen.insert(key);
                    }
                }
            }
            if (s.contains("items") && v.is_array()) {
                for (size_t i = 0; i < v.size(); ++i) {
                    std::set<std::string> inner;
                    if (!eval(v[i], s["items"], path + "[" + std::to_string(i) + "]", true, inner,
                              err)) {
                        return false;
                    }
                }
            }
            for (const auto& sub : s.value("allOf", json::array())) {
                if (!eval(v, sub, path, false, seen, err)) {
                    return false;
                }
            }
            for (const char* key : {"anyOf", "oneOf"}) {
                if (!s.contains(key)) {
                    continue;
                }
                int passed = 0;
                std::set<std::string> passedSeen;
                std::string branchErrs;
                for (const auto& sub : s[key]) {
                    std::set<std::string> branchSeen;
                    std::string branchErr;
                    if (eval(v, sub, path, false, branchSeen, branchErr)) {
                        if (passed++ == 0) {
                            passedSeen = branchSeen;
                        }
                        if (std::string(key) == "anyOf") {
                            break;
                        }
                    } else {
                        branchErrs += "\n    " + branchErr;
                    }
                }
                if (passed == 0 || (std::string(key) == "oneOf" && passed != 1)) {
                    err = path + ": no " + key + " branch matches" + branchErrs;
                    return false;
                }
                seen.insert(passedSeen.begin(), passedSeen.end());
            }
            if (s.contains("not")) {
                std::set<std::string> inner;
                std::string ignored;
                if (eval(v, s["not"], path, false, inner, ignored)) {
                    err = path + ": matches a schema it must not";
                    return false;
                }
            }
            if (s.contains("if")) {
                std::set<std::string> inner;
                std::string ignored;
                if (eval(v, s["if"], path, false, inner, ignored) && s.contains("then") &&
                    !eval(v, s["then"], path, false, seen, err)) {
                    return false;
                }
            }
            if (strict && v.is_object()) {
                for (const auto& [key, _] : v.items()) {
                    if (!seen.count(key)) {
                        err = path + ": unknown key " + key;
                        return false;
                    }
                }
            }
            return true;
        }

        const json& defs_;
    };

    Checker* gChecker = nullptr;

    void valid(const json& value, const std::string& def) {
        const std::string err = gChecker->check(value, def);
        if (!err.empty()) {
            std::fprintf(stderr, "schema %s: %s\n  value: %s\n", def.c_str(), err.c_str(),
                         value.dump().c_str());
        }
        assert(err.empty());
    }

    // a wire sample: valid, and parse → serialize gives it back unchanged
    template <typename T> T wire(const std::string& def, const json& sample) {
        valid(sample, def);
        T parsed = T::fromJson(sample);
        const json again = parsed.toJson();
        if (again != sample) {
            std::fprintf(stderr, "round trip %s:\n  in:  %s\n  out: %s\n", def.c_str(),
                         sample.dump().c_str(), again.dump().c_str());
        }
        assert(again == sample);
        return parsed;
    }

    SessionUpdate update(const json& u) {
        return wire<SessionNotification>("UpdateSessionNotification",
                                         {{"sessionId", "s1"}, {"update", u}})
            .update;
    }

    void checkerSelfTest() {
        // v1 names in v2 output must fail
        assert(!gChecker->check({{"id", "model"}, {"name", "Model"}, {"type", "boolean"},
                                 {"currentValue", true}},
                                "SessionConfigOption")
                    .empty());
        assert(!gChecker->check({{"configId", "m"}, {"name", "M"}, {"type", "boolean"},
                                 {"currentValue", true}, {"id", "m"}},
                                "SessionConfigOption")
                    .empty());
        assert(!gChecker
                    ->check({{"protocolVersion", 2},
                             {"clientCapabilities", json::object()},
                             {"info", {{"name", "x"}, {"version", "1"}}}},
                            "InitializeRequest")
                    .empty());
        // nested too: a v1 fs capability inside v2 capabilities
        assert(!gChecker
                    ->check({{"protocolVersion", 2},
                             {"capabilities", {{"fs", {{"readTextFile", true}}}}},
                             {"info", {{"name", "x"}, {"version", "1"}}}},
                            "InitializeRequest")
                    .empty());
        // and a v1 tool_call update kind is unknown, not a tool call
        assert(gChecker->check({{"sessionUpdate", "tool_call"}, {"toolCallId", "t"}}, "SessionUpdate")
                   .empty() &&
               SessionUpdate::fromJson({{"sessionUpdate", "tool_call"}}).kind ==
                   SessionUpdate::Kind::Unknown);
        // a known discriminator with a malformed body is not "unknown"
        assert(!gChecker->check({{"type", "http"}, {"name", "x"}}, "McpServer").empty());
        // an unknown variant is fine
        assert(gChecker->check({{"type", "_acme/ws"}, {"name", "x"}}, "McpServer").empty());
    }

    void initialize() {
        const auto req = wire<InitializeRequest>(
            "InitializeRequest",
            {{"protocolVersion", 2},
             {"info", {{"name", "imcode"}, {"title", "ImCode"}, {"version", "1.0"}}},
             {"capabilities",
              {{"auth", {{"terminal", json::object()}}},
               {"elicitation", {{"form", json::object()}}}}}});
        assert(req.protocolVersion == 2 && req.info.name == "imcode");
        assert(req.capabilities.authTerminal && req.capabilities.elicitation.contains("form"));

        // the v2 shape of v1 capabilities: fs and terminal dropped, terminal auth kept
        acp::ClientCapabilities v1;
        v1.readTextFile = true;
        v1.terminal = true;
        v1.authTerminal = true;
        InitializeRequest built;
        built.info = {"imcode", "", "1.0", {}};
        built.capabilities = ClientCapabilities::from(v1);
        valid(built.toJson(), "InitializeRequest");
        assert(built.toJson()["capabilities"] == json({{"auth", {{"terminal", json::object()}}}}));

        const auto res = wire<InitializeResponse>(
            "InitializeResponse",
            {{"protocolVersion", 2},
             {"info", {{"name", "claude-agent-acp"}, {"version", "0.114.0"}}},
             {"capabilities",
              {{"session",
                {{"prompt", {{"image", json::object()}, {"embeddedContext", json::object()}}},
                 {"mcp", {{"http", json::object()}}},
                 {"delete", json::object()}}}}},
             {"authMethods",
              json::array({{{"type", "agent"}, {"methodId", "oauth"}, {"name", "Log in"}},
                           {{"type", "terminal"},
                            {"methodId", "login"},
                            {"name", "Log in in a terminal"},
                            {"args", {"/login"}},
                            {"env", json::array({{{"name", "A"}, {"value", "1"}}})}}})}});
        assert(res.capabilities.session && res.capabilities.promptImage &&
               !res.capabilities.promptAudio);
        assert(res.capabilities.mcpHttp && !res.capabilities.mcpStdio &&
               res.capabilities.sessionDelete);
        assert(res.authMethods.size() == 2 && res.authMethods[0].methodId == "oauth");
        assert(res.authMethods[1].type == "terminal" && res.authMethods[1].args[0] == "/login");
        assert(res.authMethods[1].env[0].value == "1");

        // an agent without session support, and a typed build validating
        InitializeResponse bare;
        bare.info = {"a", "", "1", {}};
        valid(bare.toJson(), "InitializeResponse");
        assert(!InitializeResponse::fromJson(bare.toJson()).capabilities.session);
        AgentCapabilities caps;
        caps.session = true;
        caps.mcpStdio = true;
        caps.promptAudio = true;
        bare.capabilities = caps;
        valid(bare.toJson(), "InitializeResponse");
        const auto c2 = InitializeResponse::fromJson(bare.toJson()).capabilities;
        assert(c2.session && c2.mcpStdio && c2.promptAudio && !c2.promptImage);

        const json data = unsupportedProtocolVersion(1, {2}).toJson();
        valid(data, "Error");
        assert(data["data"]["supported"] == json::array({2}));
    }

    void sessions() {
        McpServerHttp http{"db", "http://127.0.0.1:1/mcp", {{"Authorization", "Bearer t"}}, {}};
        McpServerStdio stdio{"fs", "/usr/bin/fs-mcp", {"-v"}, {{"A", "1", {}}}, {}};
        const auto req = wire<NewSessionRequest>(
            "NewSessionRequest",
            {{"cwd", "/work"}, {"mcpServers", json::array({http.toJson(), stdio.toJson()})}});
        assert(McpServerHttp::fromJson(req.mcpServers[0]).headers[0].second == "Bearer t");
        assert(McpServerStdio::fromJson(req.mcpServers[1]).env[0].name == "A");

        const auto res = wire<NewSessionResponse>(
            "NewSessionResponse",
            {{"sessionId", "s1"},
             {"configOptions",
              json::array(
                  {{{"configId", "model"},
                    {"name", "Model"},
                    {"category", "model"},
                    {"type", "select"},
                    {"currentValue", "opus"},
                    {"options",
                     json::array({{{"groupId", "anthropic"},
                                   {"name", "Anthropic"},
                                   {"options",
                                    json::array({{{"value", "opus"}, {"name", "Opus"}},
                                                 {{"value", "haiku"}, {"name", "Haiku"}}})}}})}},
                   {{"configId", "fast"}, {"name", "Fast"}, {"type", "boolean"}, {"currentValue", false}},
                   {{"configId", "x"}, {"name", "X"}, {"type", "_acme/slider"}, {"min", 0}}})},
             {"availableCommands",
              json::array({{{"type", "command"},
                            {"name", "review"},
                            {"description", "Review"},
                            {"input", {{"type", "text"}, {"hint", "path"}}}},
                           {{"type", "command"}, {"name", "clear"}, {"description", "Clear"}}})}});
        assert(res.configOptions.size() == 3);
        assert(res.configOptions[0].options.size() == 2 &&
               res.configOptions[0].options[1].groupId == "anthropic");
        assert(res.configOptions[1].currentValue == false);
        assert(res.configOptions[2].raw["min"] == 0); // unknown type kept as sent
        assert(res.availableCommands[0].inputHint == "path" &&
               res.availableCommands[1].inputHint.empty());

        // ungrouped select options built from fields
        ConfigOption mode;
        mode.configId = "mode";
        mode.name = "Mode";
        mode.category = "mode";
        mode.type = "select";
        mode.currentValue = "ask";
        mode.options = {{"ask", "Ask", "", "", {}}, {"code", "Code", "Writes files", "", {}}};
        valid(mode.toJson(), "SessionConfigOption");

        const auto resume = wire<ResumeSessionRequest>(
            "ResumeSessionRequest",
            {{"sessionId", "s1"}, {"cwd", "/work"}, {"replayFrom", replayFromStart()}});
        assert(resume.replayFrom["type"] == "start");
        wire<ResumeSessionRequest>("ResumeSessionRequest", {{"sessionId", "s1"}, {"cwd", "/work"}});
        wire<ResumeSessionResponse>("ResumeSessionResponse", json::object());

        // set_config_option carries its type; inferred from the value when unset
        wire<SetSessionConfigOptionRequest>(
            "SetSessionConfigOptionRequest",
            {{"sessionId", "s1"}, {"configId", "model"}, {"type", "id"}, {"value", "haiku"}});
        SetSessionConfigOptionRequest flag{"s1", "fast", "", true, {}};
        valid(flag.toJson(), "SetSessionConfigOptionRequest");
        assert(flag.toJson()["type"] == "boolean");
        wire<SetSessionConfigOptionResponse>("SetSessionConfigOptionResponse",
                                             {{"configOptions", json::array()}});

        const auto prompt = wire<PromptRequest>(
            "PromptRequest",
            {{"sessionId", "s1"}, {"prompt", json::array({textBlock("hi")})}, {"idempotencyKey", "k1"}});
        assert(prompt.idempotencyKey == "k1");
        assert(wire<PromptResponse>("PromptResponse", {{"messageId", "m1"}}).messageId == "m1");
        wire<CancelSessionNotification>("CancelSessionNotification", {{"sessionId", "s1"}});
        assert(wire<CancelRequestNotification>("CancelRequestNotification", {{"requestId", 7}})
                   .requestId == 7);
        wire<CancelToolCallRequest>("CancelToolCallRequest", {{"sessionId", "s1"}, {"toolCallId", "t1"}});
        wire<CancelTerminalRequest>("CancelTerminalRequest", {{"sessionId", "s1"}, {"terminalId", "x"}});
        wire<LoginAuthRequest>("LoginAuthRequest", {{"methodId", "oauth"}});
        wire<LogoutAuthRequest>("LogoutAuthRequest", json::object());
        wire<ListSessionsRequest>("ListSessionsRequest", {{"cwd", "/work"}});
        wire<ListSessionsResponse>(
            "ListSessionsResponse",
            {{"sessions", json::array({{{"sessionId", "s1"}, {"cwd", "/work"}, {"title", "T"}}})}});
        wire<DeleteSessionRequest>("DeleteSessionRequest", {{"sessionId", "s1"}});
        wire<CloseSessionRequest>("CloseSessionRequest", {{"sessionId", "s1"}});
    }

    void permissions() {
        const json option = {{"optionId", "allow"}, {"name", "Allow"}, {"kind", "allow_once"}};
        const auto cmd = wire<RequestPermissionRequest>(
            "RequestPermissionRequest",
            {{"sessionId", "s1"},
             {"title", "Run a command"},
             {"description", "It deletes build/"},
             {"subject",
              {{"type", "command"}, {"command", "rm -rf build"}, {"cwd", "/work"}, {"toolCallId", "t1"}}},
             {"options", json::array({option})}});
        assert(cmd.subjectType == "command" && cmd.command == "rm -rf build" && cmd.cwd == "/work");
        const auto tool = wire<RequestPermissionRequest>(
            "RequestPermissionRequest",
            {{"sessionId", "s1"},
             {"title", "Edit a file"},
             {"subject", {{"type", "tool_call"}, {"toolCall", {{"toolCallId", "t2"}, {"title", "Edit"}}}}},
             {"options", json::array({option})}});
        assert(tool.toolCall.toolCallId == "t2" && fieldString(tool.toolCall.title) == "Edit");
        const auto none = wire<RequestPermissionRequest>(
            "RequestPermissionRequest",
            {{"sessionId", "s1"}, {"title", "Go on?"}, {"options", json::array({option})}});
        assert(none.subjectType.empty());
        wire<RequestPermissionResponse>("RequestPermissionResponse",
                                        {{"outcome", {{"outcome", "selected"}, {"optionId", "allow"}}}});
        wire<RequestPermissionResponse>("RequestPermissionResponse",
                                        {{"outcome", {{"outcome", "cancelled"}}}});
    }

    void updates() {
        using K = SessionUpdate::Kind;
        auto u = update({{"sessionUpdate", "agent_message_chunk"}, {"messageId", "m2"}, {"content", textBlock("he")}});
        assert(u.kind == K::AgentMessageChunk && u.text == "he" && u.messageId == "m2");

        // whole-message upserts: omitted (unchanged), null and [] (cleared), and a value
        u = update({{"sessionUpdate", "agent_message"}, {"messageId", "m2"}});
        assert(u.kind == K::AgentMessage && !u.contents);
        u = update({{"sessionUpdate", "agent_message"}, {"messageId", "m2"}, {"content", nullptr}});
        assert(u.contents && u.contents->is_null());
        u = update({{"sessionUpdate", "user_message"}, {"messageId", "m1"}, {"content", json::array()}});
        assert(u.contents && u.contents->empty());
        u = update({{"sessionUpdate", "agent_thought"},
                    {"messageId", "m3"},
                    {"content", json::array({textBlock("a"), textBlock("b")})}});
        assert(u.kind == K::AgentThought && u.text == "ab");

        // state: the turn's end and its error
        u = update({{"sessionUpdate", "state_update"}, {"state", "running"}});
        assert(u.state == "running" && u.stopReason.empty() && !u.background);
        u = update({{"sessionUpdate", "state_update"}, {"state", "idle"}, {"stopReason", "end_turn"}});
        assert(u.state == "idle" && u.stopReason == "end_turn");
        u = update({{"sessionUpdate", "state_update"},
                    {"state", "idle"},
                    {"stopReason", "error"},
                    {"error", {{"code", -32603}, {"message", "boom"}}},
                    {"background", json::array({{{"type", "terminal"}, {"terminalId", "x"}}})}});
        assert(u.error && u.error->message == "boom" && u.background->size() == 1);
        valid(SessionNotification{"s1", SessionUpdate::idleError({-32603, "boom", {}}), {}}.toJson(),
              "UpdateSessionNotification");

        // tool calls: created by the first update; omitted vs null fields; new statuses
        u = update({{"sessionUpdate", "tool_call_update"},
                    {"toolCallId", "t1"},
                    {"title", "Edit main.cpp"},
                    {"kind", "edit"},
                    {"status", "paused"},
                    {"rawInput", {{"path", "/w/main.cpp"}, {"edits", json::array({{{"old", "a"}}})}}},
                    {"rawOutput", nullptr},
                    {"capabilities", {{"cancel", json::object()}}},
                    {"_meta", {{"a", nullptr}}},
                    {"content",
                     json::array(
                         {{{"type", "content"}, {"content", textBlock("ok")}},
                          {{"type", "diff"},
                           {"changes",
                            json::array({{{"operation", "modify"}, {"path", "/w/main.cpp"}},
                                         {{"operation", "move"}, {"oldPath", "/w/a"}, {"path", "/w/b"}}})},
                           {"patch", {{"format", "git_patch"}, {"text", "--- a\n+++ b\n"}}}},
                          {{"type", "terminal"}, {"terminalId", "term1"}}})}});
        assert(u.kind == K::ToolCallUpdate && u.toolCall.toolCallId == "t1");
        assert(fieldString(u.toolCall.status) == "paused" && !u.toolCall.name);
        assert(u.toolCall.rawOutput && u.toolCall.rawOutput->is_null());
        assert(u.toolCall.contentText() == "ok\n");
        assert(u.toolCall.meta && (*u.toolCall.meta)["a"].is_null());
        u = update({{"sessionUpdate", "tool_call_content_chunk"},
                    {"toolCallId", "t1"},
                    {"content", {{"type", "content"}, {"content", textBlock("more")}}}});
        assert(u.toolCallId == "t1" && u.content["type"] == "content");
        ToolCallUpdate built;
        built.toolCallId = "t3";
        built.title = json("Read");
        built.status = json("cancelled");
        valid(SessionNotification{"s1", SessionUpdate::toolCallUpdated(built), {}}.toJson(),
              "UpdateSessionNotification");

        // terminals
        u = update({{"sessionUpdate", "terminal_update"},
                    {"terminalId", "term1"},
                    {"command", "make"},
                    {"cwd", "/w"},
                    {"size", {{"cols", 80}, {"rows", 24}}},
                    {"output", {{"data", "aGk="}}},
                    {"exitStatus", {{"exitCode", 0}}}});
        assert(u.terminalId == "term1" && u.raw["size"]["cols"] == 80);
        u = update({{"sessionUpdate", "terminal_output_chunk"}, {"terminalId", "term1"}, {"data", "aGk="}});
        assert(u.data == "aGk=");

        // plans
        u = update({{"sessionUpdate", "plan_update"},
                    {"plan",
                     {{"planId", "p1"},
                      {"type", "items"},
                      {"entries", json::array({PlanEntry{"read", "high", "pending", {}}.toJson()})}}}});
        assert(u.planType == "items" && u.entries.size() == 1);
        u = update({{"sessionUpdate", "plan_update"},
                    {"plan", {{"planId", "p2"}, {"type", "markdown"}, {"content", "# Plan"}, {"path", "/w/PLAN.md"}}}});
        assert(u.markdown == "# Plan" && u.planPath == "/w/PLAN.md");
        assert(update({{"sessionUpdate", "plan_removed"}, {"planId", "p2"}}).planId == "p2");

        // lists replace wholesale; [] clears
        u = update({{"sessionUpdate", "available_commands_update"}, {"availableCommands", json::array()}});
        assert(u.kind == K::AvailableCommandsUpdate && u.commands.empty());
        u = update({{"sessionUpdate", "config_option_update"},
                    {"configOptions",
                     json::array({{{"configId", "fast"}, {"name", "Fast"}, {"type", "boolean"}, {"currentValue", true}}})}});
        assert(u.configOptions[0].configId == "fast");

        u = update({{"sessionUpdate", "session_info_update"}, {"title", nullptr}});
        assert(u.title && u.title->is_null() && !u.updatedAt);
        u = update({{"sessionUpdate", "usage_update"}, {"used", 10}, {"size", 100}, {"cost", nullptr}});
        assert(u.used == 10 && u.cost && u.cost->is_null());
        u = update({{"sessionUpdate", "usage_update"},
                    {"used", 10},
                    {"size", 100},
                    {"cost", {{"amount", 0.5}, {"currency", "USD"}}}});
        assert((*u.cost)["amount"] == 0.5);
        u = update({{"sessionUpdate", "notice"}, {"severity", "warning"}, {"title", "Slow"}});
        assert(u.severity == "warning" && u.noticeTitle == "Slow");

        // kinds kept as sent
        update({{"sessionUpdate", "compaction_update"}, {"compactionId", "c1"}, {"status", "completed"}});
        update({{"sessionUpdate", "compaction_summary_chunk"}, {"compactionId", "c1"}, {"content", textBlock("s")}});
        update({{"sessionUpdate", "subagent_update"}, {"sessionId", "child"}, {"title", "Explorer"}});
        u = update({{"sessionUpdate", "session_message"}, {"messageId", "m9"}, {"senderSessionId", "child"},
                    {"content", json::array({textBlock("done")})}});
        assert(u.text == "done");
        update({{"sessionUpdate", "session_message_chunk"}, {"messageId", "m9"}, {"content", textBlock("d")}});
        assert(update({{"sessionUpdate", "replay_complete"}}).kind == K::ReplayComplete);

        // an unknown kind round-trips as sent
        u = update({{"sessionUpdate", "_acme/sparkle"}, {"level", 3}});
        assert(u.kind == K::Unknown && u.raw["level"] == 3);

        // builders validate
        for (const auto& b : {SessionUpdate::userMessageChunk("m1", "hi"),
                              SessionUpdate::agentThoughtChunk("m2", "hmm"),
                              SessionUpdate::userMessage("m1", json::array({textBlock("hi")})),
                              SessionUpdate::agentMessage("m2", std::nullopt),
                              SessionUpdate::running(), SessionUpdate::requiresAction(),
                              SessionUpdate::idle("cancelled"),
                              SessionUpdate::planItems("p", {PlanEntry{"x", "low", "completed", {}}}),
                              SessionUpdate::availableCommands({{"c", "C", "", {}, {}}}),
                              SessionUpdate::replayComplete()}) {
            valid(SessionNotification{"s1", b, {}}.toJson(), "UpdateSessionNotification");
        }
    }
} // namespace

int main(int argc, char** argv) {
    assert(argc > 1);
    std::ifstream file(argv[1]);
    assert(file);
    const json schema = json::parse(file);
    Checker checker(schema);
    gChecker = &checker;

    checkerSelfTest();
    initialize();
    sessions();
    permissions();
    updates();
    std::puts("PASS");
    return 0;
}
