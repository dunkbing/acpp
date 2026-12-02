#pragma once

#include "acp/types.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

// Agent Client Protocol v2 types (Preview, schema/v2/schema.json), next to the
// v1 ones in acp::. Same conventions as v1: enums are strings, content blocks
// are json, every struct carries `meta`, parsing is null-safe. Where v2 gives
// omitted, null and a value different meanings (upserts, patches) the field is
// a Field: nullopt = omitted (unchanged), json null = cleared, else the value.
//
// Leaf shapes that did not change on the wire are shared with v1 (aliases
// below); the JSON-RPC envelope, RpcError and Response are shared too.
namespace acp::v2 {

    using json = acp::json;
    using acp::Response;
    using acp::RpcError;

    constexpr int kProtocolVersion = 2;

    namespace ErrorCode {
        using namespace acp::ErrorCode;
        constexpr int UnsupportedProtocolVersion = -32022;
        // never on the wire: the handshake's answer when a v1 agent refused the
        // repeated v1 initialize; reconnect and handshake with Protocol::V1
        constexpr int ReconnectWithV1 = -32098;
    } // namespace ErrorCode

    // -32022 with {requested, supported}
    RpcError unsupportedProtocolVersion(int requested, const std::vector<int>& supported);

    using Field = std::optional<json>;
    Field getField(const json& j, const char* key);
    void putField(json& j, const char* key, const Field& field);
    // the string in a Field, "" when omitted, null or not a string
    std::string fieldString(const Field& field);

    // ------------------------------------------------------------ shared

    using acp::EnvVariable;
    using acp::Implementation;
    using acp::PermissionOption;
    using acp::PlanEntry;
    using acp::SessionInfo;
    using acp::TerminalExitStatus;
    using acp::ToolCallLocation;

    // markers are objects in v2: {} supported, omitted/null not
    struct ClientCapabilities {
        bool authTerminal = false; // auth.terminal
        json elicitation;          // {form?, url?} as sent; null = unsupported
        json meta;

        // the v2 shape of a v1 capability set (fs and terminal are gone in v2)
        static ClientCapabilities from(const acp::ClientCapabilities& v1);
        [[nodiscard]] json toJson() const;
        static ClientCapabilities fromJson(const json& j);
    };

    struct AgentCapabilities {
        bool session = false; // the baseline: new/list/resume/close/prompt/cancel
        bool promptImage = false;
        bool promptAudio = false;
        bool promptEmbeddedContext = false;
        bool mcpStdio = false;
        bool mcpHttp = false;
        bool sessionDelete = false;
        bool sessionAdditionalDirectories = false;
        json systemPrompt; // session.systemPrompt as sent
        json raw;          // full object as sent, for capabilities not lifted above
        json meta;

        [[nodiscard]] json toJson() const;
        static AgentCapabilities fromJson(const json& j);
    };

    struct AuthMethod {
        std::string methodId;
        std::string name;
        std::string description;
        std::string type = "agent"; // agent/terminal/other
        std::vector<std::string> args;
        std::vector<EnvVariable> env;
        json raw; // an unknown type as sent
        json meta;

        [[nodiscard]] json toJson() const;
        static AuthMethod fromJson(const json& j);
    };

    struct McpServerHttp {
        std::string name;
        std::string url;
        std::vector<std::pair<std::string, std::string>> headers;
        json meta;

        [[nodiscard]] json toJson() const; // with type "http"
        static McpServerHttp fromJson(const json& j);
    };

    struct McpServerStdio {
        std::string name;
        std::string command; // absolute
        std::vector<std::string> args;
        std::vector<EnvVariable> env;
        json meta;

        [[nodiscard]] json toJson() const; // with type "stdio"
        static McpServerStdio fromJson(const json& j);
    };

    struct ConfigOptionValue {
        std::string value;
        std::string name;
        std::string description;
        std::string groupId; // set when it came from a group
        json meta;

        [[nodiscard]] json toJson() const;
        static ConfigOptionValue fromJson(const json& j);
    };

    struct ConfigOption {
        std::string configId;
        std::string name;
        std::string description;
        std::string category;                   // mode/model/model_config/speed/thought_level/...
        std::string type;                       // select/boolean/other
        json currentValue;                      // value id string, or bool
        std::vector<ConfigOptionValue> options; // select: flattened, groups included
        json rawOptions;                        // select: as sent (may be grouped)
        json raw;                               // an unknown type as sent
        json meta;

        [[nodiscard]] json toJson() const;
        static ConfigOption fromJson(const json& j);
    };

    std::vector<ConfigOption> configOptionsFromJson(const json& j);
    json configOptionsToJson(const std::vector<ConfigOption>& options);

    struct AvailableCommand {
        std::string name;
        std::string description;
        std::string inputHint; // set when the command takes text input
        json raw;              // an unknown type as sent
        json meta;

        [[nodiscard]] json toJson() const;
        static AvailableCommand fromJson(const json& j);
    };

    // v2 has no tool_call: the first update for an id creates it. Every field but
    // the id is a patch
    struct ToolCallUpdate {
        std::string toolCallId;
        Field name;
        Field title;
        Field kind;     // read/edit/delete/move/search/execute/think/fetch/switch_mode/other
        Field status;   // pending/in_progress/paused/completed/failed/cancelled
        Field content;  // ToolCallContent array: content/diff/terminal/session items
        Field locations;
        Field rawInput;
        Field rawOutput;
        Field capabilities; // {cancel?}
        Field meta;         // key-level patch

        // text from every content item, best effort
        [[nodiscard]] std::string contentText() const;
        [[nodiscard]] json toJson() const;
        static ToolCallUpdate fromJson(const json& j);
    };

    // ------------------------------------------------------ client → agent

    struct InitializeRequest {
        int protocolVersion = kProtocolVersion;
        Implementation info;
        ClientCapabilities capabilities;
        json meta;

        [[nodiscard]] json toJson() const;
        static InitializeRequest fromJson(const json& j);
    };

    struct InitializeResponse {
        int protocolVersion = kProtocolVersion;
        Implementation info;
        AgentCapabilities capabilities;
        std::vector<AuthMethod> authMethods;
        json raw;
        json meta;

        [[nodiscard]] json toJson() const;
        static InitializeResponse fromJson(const json& j);
    };

    // auth/login (was authenticate)
    struct LoginAuthRequest {
        std::string methodId;
        json meta;

        [[nodiscard]] json toJson() const;
        static LoginAuthRequest fromJson(const json& j);
    };

    // empty results and meta-only params share this shape
    struct Empty {
        json meta;

        [[nodiscard]] json toJson() const;
        static Empty fromJson(const json& j);
    };
    using LoginAuthResponse = Empty;
    using LogoutAuthRequest = Empty;
    using LogoutAuthResponse = Empty;
    using CancelToolCallResponse = Empty;
    using CancelTerminalResponse = Empty;

    struct NewSessionRequest {
        std::string cwd;
        std::vector<std::string> additionalDirectories;
        json mcpServers = json::array(); // McpServer*::toJson() entries
        json systemPrompt;               // {mode, content}; null = omitted
        json meta;

        [[nodiscard]] json toJson() const;
        static NewSessionRequest fromJson(const json& j);
    };

    struct NewSessionResponse {
        std::string sessionId;
        std::vector<ConfigOption> configOptions;
        std::vector<AvailableCommand> availableCommands;
        json meta;

        [[nodiscard]] json toJson() const;
        static NewSessionResponse fromJson(const json& j);
    };

    // session/resume does what session/load did when replayFrom is set
    struct ResumeSessionRequest {
        std::string sessionId;
        std::string cwd;
        std::vector<std::string> additionalDirectories;
        json mcpServers = json::array();
        json replayFrom; // null = reattach without replay; replayFromStart() = whole history
        json systemPrompt;
        json meta;

        [[nodiscard]] json toJson() const;
        static ResumeSessionRequest fromJson(const json& j);
    };
    json replayFromStart();

    struct ResumeSessionResponse {
        std::vector<ConfigOption> configOptions;
        std::vector<AvailableCommand> availableCommands;
        json meta;

        [[nodiscard]] json toJson() const;
        static ResumeSessionResponse fromJson(const json& j);
    };

    struct SetSessionConfigOptionRequest {
        std::string sessionId;
        std::string configId;
        std::string type; // id/boolean; empty = from value (bool → boolean, else id)
        json value;
        json meta;

        [[nodiscard]] json toJson() const;
        static SetSessionConfigOptionRequest fromJson(const json& j);
    };

    struct SetSessionConfigOptionResponse {
        std::vector<ConfigOption> configOptions;
        json meta;

        [[nodiscard]] json toJson() const;
        static SetSessionConfigOptionResponse fromJson(const json& j);
    };

    struct PromptRequest {
        std::string sessionId;
        json prompt = json::array(); // content blocks, at least one
        std::string idempotencyKey;
        json meta;

        [[nodiscard]] json toJson() const;
        static PromptRequest fromJson(const json& j);
    };

    // answered once the message is inserted, not when the turn ends: the end is an
    // idle state_update
    struct PromptResponse {
        std::string messageId;
        json meta;

        [[nodiscard]] json toJson() const;
        static PromptResponse fromJson(const json& j);
    };

    struct CancelSessionNotification {
        std::string sessionId;
        json meta;

        [[nodiscard]] json toJson() const;
        static CancelSessionNotification fromJson(const json& j);
    };

    // $/cancel_request, either direction
    struct CancelRequestNotification {
        json requestId;
        json meta;

        [[nodiscard]] json toJson() const;
        static CancelRequestNotification fromJson(const json& j);
    };

    using acp::CloseSessionRequest;
    using acp::CloseSessionResponse;
    using acp::DeleteSessionRequest;
    using acp::DeleteSessionResponse;
    using acp::ListSessionsRequest;
    using acp::ListSessionsResponse;

    struct CancelToolCallRequest {
        std::string sessionId;
        std::string toolCallId;
        json meta;

        [[nodiscard]] json toJson() const;
        static CancelToolCallRequest fromJson(const json& j);
    };

    struct CancelTerminalRequest {
        std::string sessionId;
        std::string terminalId;
        json meta;

        [[nodiscard]] json toJson() const;
        static CancelTerminalRequest fromJson(const json& j);
    };

    // ------------------------------------------------------ agent → client

    struct RequestPermissionRequest {
        std::string sessionId;
        std::string title;
        std::string description;
        std::string subjectType; // tool_call/command/other; empty = no subject
        ToolCallUpdate toolCall; // tool_call subject
        std::string command;     // command subject
        std::string cwd;
        std::string toolCallId;
        std::string terminalId;
        json subjectMeta;
        json subjectRaw; // an unknown subject as sent
        std::vector<PermissionOption> options;
        json meta;

        [[nodiscard]] json toJson() const;
        static RequestPermissionRequest fromJson(const json& j);
    };
    using acp::RequestPermissionResponse;

    // session/request_permission as delivered to a v2 Client; answer through
    // ClientConnection::respondPermission(rpcId, optionId)
    struct PermissionRequest : RequestPermissionRequest {
        json rpcId;
    };

    // shortcut: same wire shape as v1 apart from validation (no `pattern`, exactly one
    // of sessionId/requestId), so v1's raw-json elicitation types are reused
    using acp::CompleteElicitationNotification;
    using acp::CreateElicitationRequest;
    using acp::CreateElicitationResponse;

    // one session/update notification
    struct SessionUpdate {
        enum class Kind {
            UserMessageChunk,
            UserMessage,
            AgentMessageChunk,
            AgentMessage,
            AgentThoughtChunk,
            AgentThought,
            StateUpdate,
            ToolCallUpdate,
            ToolCallContentChunk,
            TerminalUpdate,
            TerminalOutputChunk,
            PlanUpdate,
            PlanRemoved,
            AvailableCommandsUpdate,
            ConfigOptionUpdate,
            SessionInfoUpdate,
            UsageUpdate,
            Notice,
            CompactionUpdate,
            CompactionSummaryChunk,
            ReplayComplete,
            SubagentUpdate,
            SessionMessage,
            SessionMessageChunk,
            Unknown,
        };
        Kind kind = Kind::Unknown;
        std::string messageId;
        json content;   // chunks: the content block; tool_call_content_chunk: the item
        std::string text; // text of a chunk or whole message, best effort
        Field contents; // user_message/agent_message/agent_thought: omitted/null/array

        // state_update
        std::string state;      // running/idle/requires_action/unknown
        std::string stopReason; // idle: end_turn/max_tokens/max_turn_requests/refusal/cancelled/error
        std::optional<RpcError> error; // stopReason "error"
        Field background;              // BackgroundWork array

        acp::v2::ToolCallUpdate toolCall; // tool_call_update
        std::string toolCallId;           // tool_call_content_chunk

        std::string terminalId; // terminal_update (fields in raw), terminal_output_chunk
        std::string data;       // terminal_output_chunk: base64

        std::string planId;
        std::string planType;          // items/markdown
        std::vector<PlanEntry> entries; // items
        std::string markdown;          // markdown
        std::string planPath;          // markdown

        std::vector<AvailableCommand> commands;
        std::vector<ConfigOption> configOptions;

        Field title;     // session_info_update
        Field updatedAt; // session_info_update

        long long used = 0; // usage_update
        long long size = 0;
        Field cost; // null clears

        std::string severity; // notice (title/description in noticeTitle/description)
        std::string noticeTitle;
        std::string description;

        Field meta; // top-level _meta: a key-level patch on upserts
        json raw;   // the whole update as received; kinds without lifted fields read it

        static SessionUpdate fromJson(const json& j);
        [[nodiscard]] json toJson() const;

        // builders for agents
        static SessionUpdate userMessageChunk(const std::string& messageId, const std::string& text);
        static SessionUpdate agentMessageChunk(const std::string& messageId, const std::string& text);
        static SessionUpdate agentThoughtChunk(const std::string& messageId, const std::string& text);
        static SessionUpdate userMessage(const std::string& messageId, Field contents);
        static SessionUpdate agentMessage(const std::string& messageId, Field contents);
        static SessionUpdate running();
        static SessionUpdate requiresAction();
        static SessionUpdate idle(const std::string& stopReason);
        static SessionUpdate idleError(const RpcError& error);
        static SessionUpdate toolCallUpdated(acp::v2::ToolCallUpdate call);
        static SessionUpdate planItems(const std::string& planId, std::vector<PlanEntry> entries);
        static SessionUpdate availableCommands(std::vector<AvailableCommand> commands);
        static SessionUpdate configOptionsUpdate(std::vector<ConfigOption> options);
        static SessionUpdate replayComplete();
    };

    struct SessionNotification {
        std::string sessionId;
        SessionUpdate update;
        json meta;

        [[nodiscard]] json toJson() const;
        static SessionNotification fromJson(const json& j);
    };

    // content block helpers are unchanged from v1
    using acp::contentBlockText;
    using acp::resourceBlock;
    using acp::resourceLinkBlock;
    using acp::textBlock;

} // namespace acp::v2
