#include "acp/v2/types.hpp"

namespace acp::v2 {

    namespace {
        void putString(json& j, const char* key, const std::string& value) {
            if (!value.empty()) {
                j[key] = value;
            }
        }
        void putStrings(json& j, const char* key, const std::vector<std::string>& values) {
            if (!values.empty()) {
                j[key] = values;
            }
        }
        void putJson(json& j, const char* key, const json& value) {
            if (!value.is_null()) {
                j[key] = value;
            }
        }
        template <typename T> json toArray(const std::vector<T>& items) {
            json out = json::array();
            for (const auto& item : items) {
                out.push_back(item.toJson());
            }
            return out;
        }
        template <typename T> std::vector<T> fromArray(const json& j, const char* key) {
            std::vector<T> out;
            for (const auto& item : getArray(j, key)) {
                if (item.is_object()) {
                    out.push_back(T::fromJson(item));
                }
            }
            return out;
        }
        json pairsToArray(const std::vector<std::pair<std::string, std::string>>& pairs) {
            json out = json::array();
            for (const auto& [name, value] : pairs) {
                out.push_back({{"name", name}, {"value", value}});
            }
            return out;
        }
        std::vector<std::pair<std::string, std::string>> pairsFromArray(const json& j,
                                                                        const char* key) {
            std::vector<std::pair<std::string, std::string>> out;
            for (const auto& item : getArray(j, key)) {
                out.emplace_back(getString(item, "name"), getString(item, "value"));
            }
            return out;
        }
        // a capability marker: {} = supported, missing/null = not
        bool has(const json& j, const char* key) {
            return j.is_object() && j.contains(key) && j[key].is_object();
        }
        json marker(bool on) {
            return on ? json::object() : json();
        }
        long long getLong(const json& j, const char* key) {
            if (!j.is_object() || !j.contains(key) || !j[key].is_number_integer()) {
                return 0;
            }
            return j[key].get<long long>();
        }
        // what an omitted list of setup results means: none
        std::vector<AvailableCommand> commandsFrom(const json& j, const char* key) {
            std::vector<AvailableCommand> out;
            for (const auto& raw : getArray(j, key)) {
                AvailableCommand cmd = AvailableCommand::fromJson(raw);
                if (!cmd.name.empty()) {
                    out.push_back(std::move(cmd));
                }
            }
            return out;
        }
    } // namespace

    RpcError unsupportedProtocolVersion(int requested, const std::vector<int>& supported) {
        return RpcError{ErrorCode::UnsupportedProtocolVersion, "Unsupported protocol version",
                        {{"requested", requested}, {"supported", supported}}};
    }

    Field getField(const json& j, const char* key) {
        if (!j.is_object()) {
            return std::nullopt;
        }
        const auto it = j.find(key);
        if (it == j.end()) {
            return std::nullopt;
        }
        return Field(std::in_place, *it); // json converts to optional<json> more than one way
    }

    void putField(json& j, const char* key, const Field& field) {
        if (field) {
            j[key] = *field;
        }
    }

    std::string fieldString(const Field& field) {
        return field && field->is_string() ? field->get<std::string>() : std::string{};
    }

    // ------------------------------------------------------------ shared

    ClientCapabilities ClientCapabilities::from(const acp::ClientCapabilities& v1) {
        ClientCapabilities caps;
        caps.authTerminal = v1.authTerminal;
        caps.elicitation = v1.elicitation;
        return caps;
    }

    json ClientCapabilities::toJson() const {
        json j = json::object();
        if (authTerminal) {
            j["auth"] = {{"terminal", json::object()}};
        }
        if (elicitation.is_object()) {
            j["elicitation"] = elicitation;
        }
        putMeta(j, meta);
        return j;
    }

    ClientCapabilities ClientCapabilities::fromJson(const json& j) {
        ClientCapabilities caps;
        caps.authTerminal = has(getObject(j, "auth"), "terminal");
        if (has(j, "elicitation")) {
            caps.elicitation = j["elicitation"];
        }
        caps.meta = getMeta(j);
        return caps;
    }

    json AgentCapabilities::toJson() const {
        json j = raw.is_object() ? raw : json::object();
        if (session) {
            json s = getObject(j, "session");
            json prompt = getObject(s, "prompt");
            for (const auto& [key, on] : {std::pair{"image", promptImage},
                                          std::pair{"audio", promptAudio},
                                          std::pair{"embeddedContext", promptEmbeddedContext}}) {
                if (on) {
                    prompt[key] = json::object();
                }
            }
            if (!prompt.empty()) {
                s["prompt"] = prompt;
            }
            json mcp = getObject(s, "mcp");
            if (mcpStdio) {
                mcp["stdio"] = json::object();
            }
            if (mcpHttp) {
                mcp["http"] = json::object();
            }
            if (!mcp.empty()) {
                s["mcp"] = mcp;
            }
            if (sessionDelete) {
                s["delete"] = json::object();
            }
            if (sessionAdditionalDirectories) {
                s["additionalDirectories"] = json::object();
            }
            putJson(s, "systemPrompt", systemPrompt);
            j["session"] = s;
        }
        putMeta(j, meta);
        return j;
    }

    AgentCapabilities AgentCapabilities::fromJson(const json& j) {
        AgentCapabilities caps;
        caps.raw = j.is_object() ? j : json::object();
        caps.session = has(j, "session");
        const json s = getObject(j, "session");
        const json prompt = getObject(s, "prompt");
        caps.promptImage = has(prompt, "image");
        caps.promptAudio = has(prompt, "audio");
        caps.promptEmbeddedContext = has(prompt, "embeddedContext");
        const json mcp = getObject(s, "mcp");
        caps.mcpStdio = has(mcp, "stdio");
        caps.mcpHttp = has(mcp, "http");
        caps.sessionDelete = has(s, "delete");
        caps.sessionAdditionalDirectories = has(s, "additionalDirectories");
        if (has(s, "systemPrompt")) {
            caps.systemPrompt = s["systemPrompt"];
        }
        caps.meta = getMeta(j);
        return caps;
    }

    json AuthMethod::toJson() const {
        if (type != "agent" && type != "terminal" && raw.is_object()) {
            return raw;
        }
        json j{{"type", type}, {"methodId", methodId}, {"name", name}};
        putString(j, "description", description);
        if (type == "terminal") {
            putStrings(j, "args", args);
            if (!env.empty()) {
                j["env"] = toArray(env);
            }
        }
        putMeta(j, meta);
        return j;
    }

    AuthMethod AuthMethod::fromJson(const json& j) {
        AuthMethod m;
        m.type = getString(j, "type");
        m.methodId = getString(j, "methodId");
        m.name = getString(j, "name");
        m.description = getString(j, "description");
        m.args = getStrings(j, "args");
        m.env = fromArray<EnvVariable>(j, "env");
        if (m.type != "agent" && m.type != "terminal") {
            m.raw = j;
        }
        m.meta = getMeta(j);
        return m;
    }

    json McpServerHttp::toJson() const {
        json j{{"type", "http"}, {"name", name}, {"url", url}};
        if (!headers.empty()) {
            j["headers"] = pairsToArray(headers);
        }
        putMeta(j, meta);
        return j;
    }

    McpServerHttp McpServerHttp::fromJson(const json& j) {
        return {getString(j, "name"), getString(j, "url"), pairsFromArray(j, "headers"),
                getMeta(j)};
    }

    json McpServerStdio::toJson() const {
        json j{{"type", "stdio"}, {"name", name}, {"command", command}};
        putStrings(j, "args", args);
        if (!env.empty()) {
            j["env"] = toArray(env);
        }
        putMeta(j, meta);
        return j;
    }

    McpServerStdio McpServerStdio::fromJson(const json& j) {
        return {getString(j, "name"), getString(j, "command"), getStrings(j, "args"),
                fromArray<EnvVariable>(j, "env"), getMeta(j)};
    }

    json ConfigOptionValue::toJson() const {
        json j{{"value", value}, {"name", name}};
        putString(j, "description", description);
        putMeta(j, meta);
        return j;
    }

    ConfigOptionValue ConfigOptionValue::fromJson(const json& j) {
        ConfigOptionValue v;
        v.value = getString(j, "value");
        v.name = getString(j, "name");
        v.description = getString(j, "description");
        v.meta = getMeta(j);
        return v;
    }

    json ConfigOption::toJson() const {
        if (type != "select" && type != "boolean" && raw.is_object()) {
            return raw;
        }
        json j{{"configId", configId}, {"name", name}, {"type", type}};
        putString(j, "description", description);
        putString(j, "category", category);
        j["currentValue"] = currentValue;
        if (type == "select") {
            j["options"] = rawOptions.is_array() && !rawOptions.empty() ? rawOptions
                                                                        : toArray(options);
        }
        putMeta(j, meta);
        return j;
    }

    ConfigOption ConfigOption::fromJson(const json& j) {
        ConfigOption option;
        option.configId = getString(j, "configId");
        option.name = getString(j, "name");
        option.description = getString(j, "description");
        option.category = getString(j, "category");
        option.type = getString(j, "type");
        option.currentValue = j.is_object() ? j.value("currentValue", json()) : json();
        option.rawOptions = getArray(j, "options");
        option.meta = getMeta(j);
        if (option.type != "select" && option.type != "boolean") {
            option.raw = j;
        }
        // groups nest their options under a groupId
        for (const auto& entry : option.rawOptions) {
            if (entry.contains("options") && entry["options"].is_array()) {
                for (const auto& rawValue : entry["options"]) {
                    ConfigOptionValue value = ConfigOptionValue::fromJson(rawValue);
                    value.groupId = getString(entry, "groupId");
                    if (!value.value.empty()) {
                        option.options.push_back(std::move(value));
                    }
                }
                continue;
            }
            ConfigOptionValue value = ConfigOptionValue::fromJson(entry);
            if (!value.value.empty()) {
                option.options.push_back(std::move(value));
            }
        }
        return option;
    }

    std::vector<ConfigOption> configOptionsFromJson(const json& j) {
        const json rawOptions = j.is_array() ? j : getArray(j, "configOptions");
        std::vector<ConfigOption> out;
        for (const auto& raw : rawOptions) {
            ConfigOption option = ConfigOption::fromJson(raw);
            if (!option.configId.empty()) {
                out.push_back(std::move(option));
            }
        }
        return out;
    }

    json configOptionsToJson(const std::vector<ConfigOption>& options) {
        return toArray(options);
    }

    json AvailableCommand::toJson() const {
        if (raw.is_object()) {
            return raw;
        }
        json j{{"type", "command"}, {"name", name}, {"description", description}};
        if (!inputHint.empty()) {
            j["input"] = {{"type", "text"}, {"hint", inputHint}};
        }
        putMeta(j, meta);
        return j;
    }

    AvailableCommand AvailableCommand::fromJson(const json& j) {
        AvailableCommand cmd;
        cmd.name = getString(j, "name");
        cmd.description = getString(j, "description");
        const json input = getObject(j, "input");
        if (getString(input, "type") == "text") {
            cmd.inputHint = getString(input, "hint");
        }
        if (getString(j, "type") != "command" || (!input.empty() && cmd.inputHint.empty())) {
            cmd.raw = j; // an unknown command or input type: keep it as sent
        }
        cmd.meta = getMeta(j);
        return cmd;
    }

    std::string ToolCallUpdate::contentText() const {
        std::string out;
        if (!content || !content->is_array()) {
            return out;
        }
        for (const auto& item : *content) {
            if (getString(item, "type") == "content") {
                const std::string text = contentBlockText(getObject(item, "content"));
                if (!text.empty()) {
                    out += text + "\n";
                }
            }
        }
        return out;
    }

    json ToolCallUpdate::toJson() const {
        json j{{"toolCallId", toolCallId}};
        putField(j, "name", name);
        putField(j, "title", title);
        putField(j, "kind", kind);
        putField(j, "status", status);
        putField(j, "content", content);
        putField(j, "locations", locations);
        putField(j, "rawInput", rawInput);
        putField(j, "rawOutput", rawOutput);
        putField(j, "capabilities", capabilities);
        putField(j, "_meta", meta);
        return j;
    }

    ToolCallUpdate ToolCallUpdate::fromJson(const json& j) {
        ToolCallUpdate t;
        t.toolCallId = getString(j, "toolCallId");
        t.name = getField(j, "name");
        t.title = getField(j, "title");
        t.kind = getField(j, "kind");
        t.status = getField(j, "status");
        t.content = getField(j, "content");
        t.locations = getField(j, "locations");
        t.rawInput = getField(j, "rawInput");
        t.rawOutput = getField(j, "rawOutput");
        t.capabilities = getField(j, "capabilities");
        t.meta = getField(j, "_meta");
        return t;
    }

    // ------------------------------------------------------ client → agent

    json InitializeRequest::toJson() const {
        json j{{"protocolVersion", protocolVersion},
               {"info", info.toJson()},
               {"capabilities", capabilities.toJson()}};
        putMeta(j, meta);
        return j;
    }

    InitializeRequest InitializeRequest::fromJson(const json& j) {
        InitializeRequest r;
        r.protocolVersion = getInt(j, "protocolVersion");
        r.info = Implementation::fromJson(getObject(j, "info"));
        r.capabilities = ClientCapabilities::fromJson(getObject(j, "capabilities"));
        r.meta = getMeta(j);
        return r;
    }

    json InitializeResponse::toJson() const {
        json j{{"protocolVersion", protocolVersion},
               {"info", info.toJson()},
               {"capabilities", capabilities.toJson()}};
        if (!authMethods.empty()) {
            j["authMethods"] = toArray(authMethods);
        }
        putMeta(j, meta);
        return j;
    }

    InitializeResponse InitializeResponse::fromJson(const json& j) {
        InitializeResponse r;
        r.raw = j;
        r.protocolVersion = getInt(j, "protocolVersion");
        r.info = Implementation::fromJson(getObject(j, "info"));
        r.capabilities = AgentCapabilities::fromJson(getObject(j, "capabilities"));
        r.authMethods = fromArray<AuthMethod>(j, "authMethods");
        r.meta = getMeta(j);
        return r;
    }

    json LoginAuthRequest::toJson() const {
        json j{{"methodId", methodId}};
        putMeta(j, meta);
        return j;
    }

    LoginAuthRequest LoginAuthRequest::fromJson(const json& j) {
        return {getString(j, "methodId"), getMeta(j)};
    }

    json Empty::toJson() const {
        json j = json::object();
        putMeta(j, meta);
        return j;
    }

    Empty Empty::fromJson(const json& j) {
        return {getMeta(j)};
    }

    json NewSessionRequest::toJson() const {
        json j{{"cwd", cwd}};
        putStrings(j, "additionalDirectories", additionalDirectories);
        if (mcpServers.is_array() && !mcpServers.empty()) {
            j["mcpServers"] = mcpServers;
        }
        putJson(j, "systemPrompt", systemPrompt);
        putMeta(j, meta);
        return j;
    }

    NewSessionRequest NewSessionRequest::fromJson(const json& j) {
        NewSessionRequest r;
        r.cwd = getString(j, "cwd");
        r.additionalDirectories = getStrings(j, "additionalDirectories");
        r.mcpServers = getArray(j, "mcpServers");
        r.systemPrompt = j.is_object() ? j.value("systemPrompt", json()) : json();
        r.meta = getMeta(j);
        return r;
    }

    json NewSessionResponse::toJson() const {
        json j{{"sessionId", sessionId}};
        if (!configOptions.empty()) {
            j["configOptions"] = toArray(configOptions);
        }
        if (!availableCommands.empty()) {
            j["availableCommands"] = toArray(availableCommands);
        }
        putMeta(j, meta);
        return j;
    }

    NewSessionResponse NewSessionResponse::fromJson(const json& j) {
        NewSessionResponse r;
        r.sessionId = getString(j, "sessionId");
        r.configOptions = configOptionsFromJson(j);
        r.availableCommands = commandsFrom(j, "availableCommands");
        r.meta = getMeta(j);
        return r;
    }

    json replayFromStart() {
        return {{"type", "start"}};
    }

    json ResumeSessionRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"cwd", cwd}};
        putStrings(j, "additionalDirectories", additionalDirectories);
        if (mcpServers.is_array() && !mcpServers.empty()) {
            j["mcpServers"] = mcpServers;
        }
        putJson(j, "replayFrom", replayFrom);
        putJson(j, "systemPrompt", systemPrompt);
        putMeta(j, meta);
        return j;
    }

    ResumeSessionRequest ResumeSessionRequest::fromJson(const json& j) {
        ResumeSessionRequest r;
        r.sessionId = getString(j, "sessionId");
        r.cwd = getString(j, "cwd");
        r.additionalDirectories = getStrings(j, "additionalDirectories");
        r.mcpServers = getArray(j, "mcpServers");
        r.replayFrom = j.is_object() ? j.value("replayFrom", json()) : json();
        r.systemPrompt = j.is_object() ? j.value("systemPrompt", json()) : json();
        r.meta = getMeta(j);
        return r;
    }

    json ResumeSessionResponse::toJson() const {
        json j = json::object();
        if (!configOptions.empty()) {
            j["configOptions"] = toArray(configOptions);
        }
        if (!availableCommands.empty()) {
            j["availableCommands"] = toArray(availableCommands);
        }
        putMeta(j, meta);
        return j;
    }

    ResumeSessionResponse ResumeSessionResponse::fromJson(const json& j) {
        ResumeSessionResponse r;
        r.configOptions = configOptionsFromJson(j);
        r.availableCommands = commandsFrom(j, "availableCommands");
        r.meta = getMeta(j);
        return r;
    }

    json SetSessionConfigOptionRequest::toJson() const {
        json j{{"sessionId", sessionId},
               {"configId", configId},
               {"type", !type.empty() ? type : value.is_boolean() ? "boolean" : "id"},
               {"value", value}};
        putMeta(j, meta);
        return j;
    }

    SetSessionConfigOptionRequest SetSessionConfigOptionRequest::fromJson(const json& j) {
        SetSessionConfigOptionRequest r;
        r.sessionId = getString(j, "sessionId");
        r.configId = getString(j, "configId");
        r.type = getString(j, "type");
        r.value = j.is_object() ? j.value("value", json()) : json();
        r.meta = getMeta(j);
        return r;
    }

    json SetSessionConfigOptionResponse::toJson() const {
        json j{{"configOptions", toArray(configOptions)}};
        putMeta(j, meta);
        return j;
    }

    SetSessionConfigOptionResponse SetSessionConfigOptionResponse::fromJson(const json& j) {
        return {configOptionsFromJson(j), getMeta(j)};
    }

    json PromptRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"prompt", prompt}};
        putString(j, "idempotencyKey", idempotencyKey);
        putMeta(j, meta);
        return j;
    }

    PromptRequest PromptRequest::fromJson(const json& j) {
        PromptRequest r;
        r.sessionId = getString(j, "sessionId");
        r.prompt = getArray(j, "prompt");
        r.idempotencyKey = getString(j, "idempotencyKey");
        r.meta = getMeta(j);
        return r;
    }

    json PromptResponse::toJson() const {
        json j{{"messageId", messageId}};
        putMeta(j, meta);
        return j;
    }

    PromptResponse PromptResponse::fromJson(const json& j) {
        return {getString(j, "messageId"), getMeta(j)};
    }

    json CancelSessionNotification::toJson() const {
        json j{{"sessionId", sessionId}};
        putMeta(j, meta);
        return j;
    }

    CancelSessionNotification CancelSessionNotification::fromJson(const json& j) {
        return {getString(j, "sessionId"), getMeta(j)};
    }

    json CancelRequestNotification::toJson() const {
        json j{{"requestId", requestId}};
        putMeta(j, meta);
        return j;
    }

    CancelRequestNotification CancelRequestNotification::fromJson(const json& j) {
        return {j.is_object() ? j.value("requestId", json()) : json(), getMeta(j)};
    }

    json CancelToolCallRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"toolCallId", toolCallId}};
        putMeta(j, meta);
        return j;
    }

    CancelToolCallRequest CancelToolCallRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getString(j, "toolCallId"), getMeta(j)};
    }

    json CancelTerminalRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"terminalId", terminalId}};
        putMeta(j, meta);
        return j;
    }

    CancelTerminalRequest CancelTerminalRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getString(j, "terminalId"), getMeta(j)};
    }

    // ------------------------------------------------------ agent → client

    json RequestPermissionRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"title", title}, {"options", toArray(options)}};
        putString(j, "description", description);
        if (subjectType == "tool_call") {
            j["subject"] = {{"type", "tool_call"}, {"toolCall", toolCall.toJson()}};
        } else if (subjectType == "command") {
            json s{{"type", "command"}, {"command", command}, {"cwd", cwd}};
            putString(s, "toolCallId", toolCallId);
            putString(s, "terminalId", terminalId);
            putMeta(s, subjectMeta);
            j["subject"] = s;
        } else if (subjectRaw.is_object()) {
            j["subject"] = subjectRaw;
        }
        putMeta(j, meta);
        return j;
    }

    RequestPermissionRequest RequestPermissionRequest::fromJson(const json& j) {
        RequestPermissionRequest r;
        r.sessionId = getString(j, "sessionId");
        r.title = getString(j, "title");
        r.description = getString(j, "description");
        r.options = fromArray<PermissionOption>(j, "options");
        r.meta = getMeta(j);
        const json subject = getObject(j, "subject");
        r.subjectType = getString(subject, "type");
        if (r.subjectType == "tool_call") {
            r.toolCall = ToolCallUpdate::fromJson(getObject(subject, "toolCall"));
        } else if (r.subjectType == "command") {
            r.command = getString(subject, "command");
            r.cwd = getString(subject, "cwd");
            r.toolCallId = getString(subject, "toolCallId");
            r.terminalId = getString(subject, "terminalId");
            r.subjectMeta = getMeta(subject);
        } else if (!subject.empty()) {
            r.subjectRaw = subject;
        }
        return r;
    }

    // ------------------------------------------------------ session/update

    namespace {
        using Kind = SessionUpdate::Kind;

        constexpr std::pair<Kind, const char*> kKinds[] = {
            {Kind::UserMessageChunk, "user_message_chunk"},
            {Kind::UserMessage, "user_message"},
            {Kind::AgentMessageChunk, "agent_message_chunk"},
            {Kind::AgentMessage, "agent_message"},
            {Kind::AgentThoughtChunk, "agent_thought_chunk"},
            {Kind::AgentThought, "agent_thought"},
            {Kind::StateUpdate, "state_update"},
            {Kind::ToolCallUpdate, "tool_call_update"},
            {Kind::ToolCallContentChunk, "tool_call_content_chunk"},
            {Kind::TerminalUpdate, "terminal_update"},
            {Kind::TerminalOutputChunk, "terminal_output_chunk"},
            {Kind::PlanUpdate, "plan_update"},
            {Kind::PlanRemoved, "plan_removed"},
            {Kind::AvailableCommandsUpdate, "available_commands_update"},
            {Kind::ConfigOptionUpdate, "config_option_update"},
            {Kind::SessionInfoUpdate, "session_info_update"},
            {Kind::UsageUpdate, "usage_update"},
            {Kind::Notice, "notice"},
            {Kind::CompactionUpdate, "compaction_update"},
            {Kind::CompactionSummaryChunk, "compaction_summary_chunk"},
            {Kind::ReplayComplete, "replay_complete"},
            {Kind::SubagentUpdate, "subagent_update"},
            {Kind::SessionMessage, "session_message"},
            {Kind::SessionMessageChunk, "session_message_chunk"},
        };

        Kind kindOf(const std::string& name) {
            for (const auto& [kind, wire] : kKinds) {
                if (name == wire) {
                    return kind;
                }
            }
            return Kind::Unknown;
        }
        const char* kindName(Kind kind) {
            for (const auto& [k, wire] : kKinds) {
                if (k == kind) {
                    return wire;
                }
            }
            return "";
        }

        bool isChunk(Kind k) {
            return k == Kind::UserMessageChunk || k == Kind::AgentMessageChunk ||
                   k == Kind::AgentThoughtChunk;
        }
        bool isMessage(Kind k) {
            return k == Kind::UserMessage || k == Kind::AgentMessage || k == Kind::AgentThought;
        }
        // kinds whose fields are not lifted: toJson() sends raw back
        bool rawOnly(Kind k) {
            return k == Kind::Unknown || k == Kind::TerminalUpdate ||
                   k == Kind::CompactionUpdate || k == Kind::CompactionSummaryChunk ||
                   k == Kind::SubagentUpdate || k == Kind::SessionMessage ||
                   k == Kind::SessionMessageChunk;
        }

        std::string blocksText(const Field& blocks) {
            std::string out;
            if (blocks && blocks->is_array()) {
                for (const auto& b : *blocks) {
                    out += contentBlockText(b); // adjacent text blocks join without a separator
                }
            }
            return out;
        }
    } // namespace

    SessionUpdate SessionUpdate::fromJson(const json& j) {
        SessionUpdate u;
        u.raw = j;
        u.meta = getField(j, "_meta");
        u.kind = kindOf(getString(j, "sessionUpdate"));
        u.messageId = getString(j, "messageId");
        if (isChunk(u.kind) || u.kind == Kind::SessionMessageChunk ||
            u.kind == Kind::CompactionSummaryChunk) {
            u.content = getObject(j, "content");
            u.text = contentBlockText(u.content);
        } else if (isMessage(u.kind) || u.kind == Kind::SessionMessage) {
            u.contents = getField(j, "content");
            u.text = blocksText(u.contents);
        }
        switch (u.kind) {
        case Kind::StateUpdate: {
            u.state = getString(j, "state");
            u.stopReason = getString(j, "stopReason");
            u.background = getField(j, "background");
            if (j.contains("error") && j["error"].is_object()) {
                u.error = RpcError::fromJson(j["error"]);
            }
            break;
        }
        case Kind::ToolCallUpdate:
            u.toolCall = acp::v2::ToolCallUpdate::fromJson(j);
            u.toolCallId = u.toolCall.toolCallId;
            break;
        case Kind::ToolCallContentChunk:
            u.toolCallId = getString(j, "toolCallId");
            u.content = getObject(j, "content");
            break;
        case Kind::TerminalUpdate:
            u.terminalId = getString(j, "terminalId");
            break;
        case Kind::TerminalOutputChunk:
            u.terminalId = getString(j, "terminalId");
            u.data = getString(j, "data");
            break;
        case Kind::PlanUpdate: {
            const json plan = getObject(j, "plan");
            u.planId = getString(plan, "planId");
            u.planType = getString(plan, "type");
            u.entries = fromArray<PlanEntry>(plan, "entries");
            u.markdown = getString(plan, "content");
            u.planPath = getString(plan, "path");
            break;
        }
        case Kind::PlanRemoved:
            u.planId = getString(j, "planId");
            break;
        case Kind::AvailableCommandsUpdate:
            u.commands = commandsFrom(j, "availableCommands");
            break;
        case Kind::ConfigOptionUpdate:
            u.configOptions = configOptionsFromJson(j);
            break;
        case Kind::SessionInfoUpdate:
            u.title = getField(j, "title");
            u.updatedAt = getField(j, "updatedAt");
            break;
        case Kind::UsageUpdate:
            u.used = getLong(j, "used");
            u.size = getLong(j, "size");
            u.cost = getField(j, "cost");
            break;
        case Kind::Notice:
            u.severity = getString(j, "severity");
            u.noticeTitle = getString(j, "title");
            u.description = getString(j, "description");
            break;
        default:
            break;
        }
        return u;
    }

    json SessionUpdate::toJson() const {
        if (rawOnly(kind)) {
            return raw.is_object() ? raw : json::object();
        }
        json j;
        if (isChunk(kind)) {
            j["messageId"] = messageId;
            j["content"] = content.is_object() ? content : textBlock(text);
        } else if (isMessage(kind)) {
            j["messageId"] = messageId;
            putField(j, "content", contents);
        }
        switch (kind) {
        case Kind::StateUpdate:
            j["state"] = state;
            putString(j, "stopReason", stopReason);
            if (error) {
                j["error"] = error->toJson();
            }
            putField(j, "background", background);
            break;
        case Kind::ToolCallUpdate:
            j = toolCall.toJson();
            break;
        case Kind::ToolCallContentChunk:
            j["toolCallId"] = toolCallId;
            j["content"] = content;
            break;
        case Kind::TerminalOutputChunk:
            j["terminalId"] = terminalId;
            j["data"] = data;
            break;
        case Kind::PlanUpdate: {
            json plan{{"planId", planId}, {"type", planType}};
            if (planType == "items") {
                plan["entries"] = toArray(entries);
            } else if (planType == "markdown") {
                plan["content"] = markdown;
                putString(plan, "path", planPath);
            }
            j["plan"] = plan;
            break;
        }
        case Kind::PlanRemoved:
            j["planId"] = planId;
            break;
        case Kind::AvailableCommandsUpdate:
            j["availableCommands"] = toArray(commands);
            break;
        case Kind::ConfigOptionUpdate:
            j["configOptions"] = toArray(configOptions);
            break;
        case Kind::SessionInfoUpdate:
            putField(j, "title", title);
            putField(j, "updatedAt", updatedAt);
            break;
        case Kind::UsageUpdate:
            j["used"] = used;
            j["size"] = size;
            putField(j, "cost", cost);
            break;
        case Kind::Notice:
            j["severity"] = severity;
            j["title"] = noticeTitle;
            putString(j, "description", description);
            break;
        default:
            break;
        }
        if (j.is_null()) {
            j = json::object();
        }
        j["sessionUpdate"] = kindName(kind);
        if (kind != Kind::ToolCallUpdate) { // its _meta is the tool call's, already in place
            putField(j, "_meta", meta);
        }
        return j;
    }

    namespace {
        SessionUpdate chunk(Kind kind, const std::string& messageId, const std::string& text) {
            SessionUpdate u;
            u.kind = kind;
            u.messageId = messageId;
            u.text = text;
            u.content = textBlock(text);
            return u;
        }
        SessionUpdate message(Kind kind, const std::string& messageId, Field contents) {
            SessionUpdate u;
            u.kind = kind;
            u.messageId = messageId;
            u.contents = std::move(contents);
            u.text = blocksText(u.contents);
            return u;
        }
        SessionUpdate stateUpdate(const std::string& state) {
            SessionUpdate u;
            u.kind = Kind::StateUpdate;
            u.state = state;
            return u;
        }
    } // namespace

    SessionUpdate SessionUpdate::userMessageChunk(const std::string& messageId,
                                                  const std::string& text) {
        return chunk(Kind::UserMessageChunk, messageId, text);
    }
    SessionUpdate SessionUpdate::agentMessageChunk(const std::string& messageId,
                                                   const std::string& text) {
        return chunk(Kind::AgentMessageChunk, messageId, text);
    }
    SessionUpdate SessionUpdate::agentThoughtChunk(const std::string& messageId,
                                                   const std::string& text) {
        return chunk(Kind::AgentThoughtChunk, messageId, text);
    }
    SessionUpdate SessionUpdate::userMessage(const std::string& messageId, Field contents) {
        return message(Kind::UserMessage, messageId, std::move(contents));
    }
    SessionUpdate SessionUpdate::agentMessage(const std::string& messageId, Field contents) {
        return message(Kind::AgentMessage, messageId, std::move(contents));
    }
    SessionUpdate SessionUpdate::running() {
        return stateUpdate("running");
    }
    SessionUpdate SessionUpdate::requiresAction() {
        return stateUpdate("requires_action");
    }
    SessionUpdate SessionUpdate::idle(const std::string& stopReason) {
        SessionUpdate u = stateUpdate("idle");
        u.stopReason = stopReason;
        return u;
    }
    SessionUpdate SessionUpdate::idleError(const RpcError& error) {
        SessionUpdate u = idle("error");
        u.error = error;
        return u;
    }
    SessionUpdate SessionUpdate::toolCallUpdated(acp::v2::ToolCallUpdate call) {
        SessionUpdate u;
        u.kind = Kind::ToolCallUpdate;
        u.toolCallId = call.toolCallId;
        u.toolCall = std::move(call);
        return u;
    }
    SessionUpdate SessionUpdate::planItems(const std::string& planId,
                                           std::vector<PlanEntry> entries) {
        SessionUpdate u;
        u.kind = Kind::PlanUpdate;
        u.planId = planId;
        u.planType = "items";
        u.entries = std::move(entries);
        return u;
    }
    SessionUpdate SessionUpdate::availableCommands(std::vector<AvailableCommand> commands) {
        SessionUpdate u;
        u.kind = Kind::AvailableCommandsUpdate;
        u.commands = std::move(commands);
        return u;
    }
    SessionUpdate SessionUpdate::configOptionsUpdate(std::vector<ConfigOption> options) {
        SessionUpdate u;
        u.kind = Kind::ConfigOptionUpdate;
        u.configOptions = std::move(options);
        return u;
    }
    SessionUpdate SessionUpdate::replayComplete() {
        SessionUpdate u;
        u.kind = Kind::ReplayComplete;
        u.raw = {{"sessionUpdate", "replay_complete"}};
        return u;
    }

    json SessionNotification::toJson() const {
        json j{{"sessionId", sessionId}, {"update", update.toJson()}};
        putMeta(j, meta);
        return j;
    }

    SessionNotification SessionNotification::fromJson(const json& j) {
        SessionNotification n;
        n.sessionId = getString(j, "sessionId");
        n.update = SessionUpdate::fromJson(getObject(j, "update"));
        n.meta = getMeta(j);
        return n;
    }

} // namespace acp::v2
