// The MCP protocol layer (the NoxMCP library: NoxCore/vendors/NoxMCP, <NoxMcp/McpProtocol.h>): HTTP checks, JSON-RPC, version negotiation, tools, validation, access.
// Included by ToolsTest.cpp when NOX_TOOLS_TEST_MCP is defined (the editor's MCP sources are part of the test then).
#include <NoxMcp/McpProtocol.h>

#include <thread>

namespace Nox::Mcp {} // (the engine's MCP tools: their headers come below)

namespace McpTest
{
    // The protocol layer is the NoxMCP library's (namespace NoxMcp); the engine's tools and helpers stay in Nox::Mcp.
    using namespace NoxMcp;
    using namespace Nox::Mcp;
    constexpr const char* Token = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

    HttpRequest Post(const Json& body, const char* token = Token, const char* host = "127.0.0.1:8765")
    {
        HttpRequest request;
        request.Method = "POST";
        request.Headers["host"] = host;
        if (token)
            request.Headers["authorization"] = std::string("Bearer ") + token;
        request.Headers["content-type"] = "application/json";
        request.Body = body.dump();
        return request;
    }

    Json Rpc(const std::string& method, const Json& params = Json::object(), int id = 1)
    {
        return Json{ { "jsonrpc", "2.0" }, { "id", id }, { "method", method }, { "params", params } };
    }

    Json BodyOf(const HttpReply& reply)
    {
        try { return Json::parse(reply.Body); } catch (...) { return Json(); }
    }
}

static void TestMcp()
{
    using namespace McpTest;
    SECTION("MCP protocol");

    Settings settings;
    settings.Token = Token;
    settings.Port = 8765;
    settings.Access = NoxMcp::ToolAccess::Write;
    settings.Instructions = "Test server";
    Protocol protocol(settings);

    Tool echo;
    echo.Name = "echo";
    echo.Description = "Repeats a text";
    echo.InputSchema = Schema().String("text", "What to repeat", true).Integer("times", "How often", false, 1, 5);
    echo.Handler = [](const Json& arguments, ToolDone done)
    {
        std::string text;
        for (int index = 0; index < arguments.value("times", 1); ++index)
            text += arguments["text"].get<std::string>();
        done(ToolResult::Data(Json{ { "text", text } }));
    };
    protocol.AddTool(echo);
    Tool later;
    later.Name = "later";
    later.Description = "Answers from another thread a little later (like a screenshot a frame after)";
    later.Handler = [](const Json&, ToolDone done)
    {
        std::thread([done]() { std::this_thread::sleep_for(std::chrono::milliseconds(30)); done(ToolResult::Text("late")); }).detach();
    };
    protocol.AddTool(later);
    Tool quit;
    quit.Name = "quit";
    quit.Description = "Needs execute access";
    quit.Access = NoxMcp::ToolAccess::Execute;
    quit.Destructive = true;
    quit.Handler = [](const Json&, ToolDone done) { done(ToolResult::Text("quit")); };
    protocol.AddTool(quit);

    // HTTP checks: token, Host, Origin, method, version header.
    HttpReply reply = protocol.Handle(Post(Rpc("ping"), nullptr));
    CHECK(reply.Status == 401 && reply.Headers.count("WWW-Authenticate"), "no token: 401 ({})", reply.Status);
    reply = protocol.Handle(Post(Rpc("ping"), "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdeX"));
    CHECK(reply.Status == 401, "a wrong token: 401 ({})", reply.Status);
    reply = protocol.Handle(Post(Rpc("ping"), Token, "evil.example:8765"));
    CHECK(reply.Status == 403, "another Host (DNS rebinding): 403 ({})", reply.Status);
    HttpRequest fromPage = Post(Rpc("ping"));
    fromPage.Headers["origin"] = "https://evil.example";
    CHECK(protocol.Handle(fromPage).Status == 403, "a web page's Origin: 403");
    HttpRequest ownOrigin = Post(Rpc("ping"));
    ownOrigin.Headers["origin"] = "http://localhost:8765";
    ownOrigin.Headers["host"] = "localhost:8765";
    CHECK(protocol.Handle(ownOrigin).Status == 200, "its own origin and localhost: accepted");
    HttpRequest get = Post(Rpc("ping"));
    get.Method = "GET";
    reply = protocol.Handle(get);
    CHECK(reply.Status == 405 && reply.Headers["Allow"] == "POST", "GET (no event stream): 405, Allow: POST");
    HttpRequest oldVersion = Post(Rpc("ping"));
    oldVersion.Headers["mcp-protocol-version"] = "2024-11-05";
    CHECK(protocol.Handle(oldVersion).Status == 400, "an unsupported MCP-Protocol-Version header: 400");

    // JSON-RPC: parse errors, batches, notifications.
    HttpRequest garbage = Post(Json::object());
    garbage.Body = "{not json";
    reply = protocol.Handle(garbage);
    CHECK(reply.Status == 400 && BodyOf(reply)["error"]["code"] == RpcError::ParseError, "not JSON: parse error -32700");
    reply = protocol.Handle(Post(Json::array({ Rpc("ping") })));
    CHECK(BodyOf(reply)["error"]["code"] == RpcError::InvalidRequest, "a batch: invalid request (none in 2025-06-18)");
    reply = protocol.Handle(Post(Json{ { "jsonrpc", "2.0" }, { "method", "notifications/initialized" } }));
    CHECK(reply.Status == 202 && reply.Body.empty(), "a notification: 202 without a body ({})", reply.Status);
    reply = protocol.Handle(Post(Rpc("nonsense")));
    CHECK(BodyOf(reply)["error"]["code"] == RpcError::MethodNotFound, "an unknown method: -32601");

    // initialize: the client's revision when supported, else the newest.
    reply = protocol.Handle(Post(Rpc("initialize", Json{ { "protocolVersion", "2025-03-26" }, { "capabilities", Json::object() },
                                                         { "clientInfo", Json{ { "name", "test-client" }, { "version", "1" } } } })));
    Json body = BodyOf(reply);
    CHECK(body["result"]["protocolVersion"] == "2025-03-26" && body["result"]["capabilities"].contains("tools") &&
          body["result"]["serverInfo"]["name"] == "nox-editor" && body["result"]["instructions"] == "Test server",
          "initialize with 2025-03-26: answered with it, tools capability, server info, instructions");
    reply = protocol.Handle(Post(Rpc("initialize", Json{ { "protocolVersion", "2099-01-01" } })));
    CHECK(BodyOf(reply)["result"]["protocolVersion"] == LatestProtocolVersion, "an unknown revision: the server's newest ({})",
          BodyOf(reply)["result"]["protocolVersion"].dump());
    CHECK(BodyOf(protocol.Handle(Post(Rpc("ping", Json::object(), 7))))["id"] == 7, "ping answers with the request's id");

    // tools/list: only what the access grants, with annotations.
    body = BodyOf(protocol.Handle(Post(Rpc("tools/list"))));
    const Json& tools = body["result"]["tools"];
    bool hasQuit = false;
    for (const Json& tool : tools)
        hasQuit |= tool["name"] == "quit";
    CHECK(tools.size() == 2 && !hasQuit && tools[0]["inputSchema"]["required"][0] == "text" && tools[0]["annotations"]["readOnlyHint"] == true,
          "tools/list: {} tools for write access (the execute one hidden), schema and annotations", tools.size());

    // tools/call: result, structured content, validation, unknown tool, access, late answers.
    body = BodyOf(protocol.Handle(Post(Rpc("tools/call", Json{ { "name", "echo" }, { "arguments", Json{ { "text", "ab" }, { "times", 3 } } } }))));
    CHECK(body["result"]["isError"] == false && body["result"]["structuredContent"]["text"] == "ababab" &&
          body["result"]["content"][0]["type"] == "text", "a call: structured and text content ({})", body["result"]["structuredContent"].dump());
    body = BodyOf(protocol.Handle(Post(Rpc("tools/call", Json{ { "name", "echo" }, { "arguments", Json{ { "times", 2 } } } }))));
    CHECK(body["result"]["isError"] == true && body["result"]["content"][0]["text"].get<std::string>().find("'text' is required") != std::string::npos,
          "a missing required argument: an error result the model can read");
    body = BodyOf(protocol.Handle(Post(Rpc("tools/call", Json{ { "name", "echo" }, { "arguments", Json{ { "text", "a" }, { "times", 9 } } } }))));
    CHECK(body["result"]["isError"] == true, "out of the schema's range: refused ({})", body["result"]["content"][0]["text"].dump());
    body = BodyOf(protocol.Handle(Post(Rpc("tools/call", Json{ { "name", "echo" }, { "arguments", Json{ { "text", 5 } } } }))));
    CHECK(body["result"]["isError"] == true, "a wrong type: refused ({})", body["result"]["content"][0]["text"].dump());
    body = BodyOf(protocol.Handle(Post(Rpc("tools/call", Json{ { "name", "echo" }, { "arguments", Json{ { "text", "a" }, { "extra", 1 } } } }))));
    CHECK(body["result"]["isError"] == true, "an unknown argument: refused ({})", body["result"]["content"][0]["text"].dump());
    body = BodyOf(protocol.Handle(Post(Rpc("tools/call", Json{ { "name", "missing" } }))));
    CHECK(body["error"]["code"] == RpcError::InvalidParams, "an unknown tool: -32602");
    body = BodyOf(protocol.Handle(Post(Rpc("tools/call", Json{ { "name", "quit" } }))));
    CHECK(body["result"]["isError"] == true && body["result"]["content"][0]["text"].get<std::string>().find("execute") != std::string::npos,
          "a tool above the granted access: refused");
    protocol.SetAccess(NoxMcp::ToolAccess::Execute);
    body = BodyOf(protocol.Handle(Post(Rpc("tools/call", Json{ { "name", "quit" } }))));
    CHECK(body["result"]["isError"] == false, "granted execute: it runs");
    body = BodyOf(protocol.Handle(Post(Rpc("tools/call", Json{ { "name", "later" } }))));
    CHECK(body["result"]["content"][0]["text"] == "late", "a tool that answers later from another thread");

    // Several clients at once.
    std::vector<std::thread> clients;
    std::atomic<int> good{ 0 };
    for (int client = 0; client < 8; ++client)
        clients.emplace_back([&, client]()
        {
            for (int call = 0; call < 25; ++call)
            {
                Json answer = BodyOf(protocol.Handle(Post(Rpc("tools/call", Json{ { "name", "echo" }, { "arguments", Json{ { "text", std::to_string(client) } } } },
                                                              call))));
                good += answer["id"] == call && answer["result"]["structuredContent"]["text"] == std::to_string(client);
            }
        });
    for (std::thread& thread : clients)
        thread.join();
    CHECK(good == 200, "8 clients x 25 calls at once: {} of 200 right", good.load());

    // Helpers.
    const std::string token = GenerateToken();
    CHECK(token.size() == 64 && token != GenerateToken(), "a token: 64 hex characters, different each time");
    const uint8_t bytes[] = { 'M', 'a', 'n' , 'y' };
    CHECK(Base64(bytes, 3) == "TWFu" && Base64(bytes, 4) == "TWFueQ==" && Base64(bytes, 2) == "TWE=", "base64 ({} {} {})", Base64(bytes, 3),
          Base64(bytes, 4), Base64(bytes, 2));
    CHECK(ConstantTimeEquals("abc", "abc") && !ConstantTimeEquals("abc", "abd") && !ConstantTimeEquals("abc", "ab"), "constant-time compare");
}

#ifdef NOX_TOOLS_TEST_MCP_SERVER
// The HTTP transport (McpServer) end to end: real sockets on 127.0.0.1, a thread standing in for the editor's main thread.
#include <NoxMcp/McpServer.h>
#include "httplib.h"

static void TestMcpServer()
{
    using namespace McpTest;
    SECTION("MCP server over HTTP");
    constexpr uint16_t port = 18765;

    std::atomic<bool> running{ true };
    std::atomic<int> frames{ 0 };
    std::vector<ToolDone> deferred; // answered a "frame" later, like a screenshot
    std::mutex deferredMutex;
    std::thread::id mainThread;

    Tool where;
    where.Name = "where";
    where.Description = "Says whether it ran on the main thread";
    where.Handler = [&](const Json&, ToolDone done) { done(ToolResult::Data(Json{ { "main", std::this_thread::get_id() == mainThread } })); };
    Tool nextFrame;
    nextFrame.Name = "next_frame";
    nextFrame.Description = "Answers on a later frame";
    nextFrame.Handler = [&](const Json&, ToolDone done)
    {
        std::lock_guard lock(deferredMutex);
        deferred.push_back(done);
    };
    Tool never;
    never.Name = "never";
    never.Description = "Never answers (Stop must still end the wait)";
    never.Handler = [](const Json&, ToolDone) {};

    Settings settings;
    settings.Token = Token;
    settings.Port = port;
    NoxMcp::McpServer server;
    std::string error;
    const bool started = server.Start(settings, { where, nextFrame, never }, error);
    CHECK(started, "listens on 127.0.0.1:{} {}", port, error);
    if (!started)
        return;
    NoxMcp::McpServer second;
    std::string secondError;
    CHECK(!second.Start(settings, {}, secondError) && !secondError.empty(), "a second server on the same port is refused: '{}'", secondError);

    // The "editor": pumps once a frame, answers deferred calls one frame later.
    std::thread editor([&]()
    {
        mainThread = std::this_thread::get_id();
        while (running)
        {
            std::vector<ToolDone> due;
            {
                std::lock_guard lock(deferredMutex);
                due.swap(deferred);
            }
            server.Pump();
            for (ToolDone& done : due)
                done(ToolResult::Text(std::format("answered at frame {}", frames.load())));
            ++frames;
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    });
    while (mainThread == std::thread::id())
        std::this_thread::yield();

    httplib::Client client("127.0.0.1", port);
    client.set_read_timeout(10, 0);
    const httplib::Headers headers{ { "Authorization", std::string("Bearer ") + Token } };
    auto post = [&](const Json& body, const httplib::Headers& with) { return client.Post("/mcp", with, body.dump(), "application/json"); };

    auto noToken = post(Rpc("ping"), {});
    CHECK(noToken && noToken->status == 401, "over HTTP without the token: 401");
    auto init = post(Rpc("initialize", Json{ { "protocolVersion", "2025-06-18" } }), headers);
    CHECK(init && init->status == 200 && BodyOf(HttpReply{ 200, "", {}, init->body })["result"]["protocolVersion"] == "2025-06-18",
          "initialize over HTTP");
    auto notification = post(Json{ { "jsonrpc", "2.0" }, { "method", "notifications/initialized" } }, headers);
    CHECK(notification && notification->status == 202, "the initialized notification: 202");
    auto call = post(Rpc("tools/call", Json{ { "name", "where" } }), headers);
    Json answer = call ? Json::parse(call->body) : Json();
    CHECK(answer["result"]["structuredContent"]["main"] == true, "a tool runs on the editor's thread, not the HTTP one");
    const int before = frames;
    auto later = post(Rpc("tools/call", Json{ { "name", "next_frame" } }), headers);
    answer = later ? Json::parse(later->body) : Json();
    CHECK(answer["result"]["content"][0]["text"].get<std::string>().rfind("answered at frame", 0) == 0 && frames > before,
          "a tool answering on a later frame: '{}'", answer["result"]["content"][0]["text"].get<std::string>());

    // Concurrent clients: every answer back to its own request.
    std::vector<std::thread> clients;
    std::atomic<int> good{ 0 };
    for (int index = 0; index < 6; ++index)
        clients.emplace_back([&, index]()
        {
            httplib::Client own("127.0.0.1", port);
            for (int request = 0; request < 10; ++request)
            {
                auto reply = own.Post("/mcp", headers, Rpc("tools/call", Json{ { "name", "where" } }, index * 100 + request).dump(), "application/json");
                if (reply && reply->status == 200 && Json::parse(reply->body)["id"] == index * 100 + request)
                    ++good;
            }
        });
    for (std::thread& thread : clients)
        thread.join();
    CHECK(good == 60, "6 HTTP clients x 10 calls: {} of 60 answered", good.load());

    // A call that never answers: Stop ends its wait (the HTTP thread is not stuck for the 60 s time-out).
    std::thread stuck([&]() { post(Rpc("tools/call", Json{ { "name", "never" } }), headers); });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const auto stopStart = std::chrono::steady_clock::now();
    server.Stop();
    stuck.join();
    const double stopSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - stopStart).count();
    CHECK(stopSeconds < 2.0 && !server.IsRunning(), "Stop with a call waiting returns in {:.2f} s", stopSeconds);
    running = false;
    editor.join();
}

// MCP5: the client the editor forwards runtime_call with (CallServer), against a real server; and the project's token file.
#include <NoxMcp/McpClient.h>
#include "McpProjectFiles.h"

static void TestMcpClient()
{
    using namespace McpTest;
    SECTION("MCP client (runtime_call) and the token file");
    constexpr uint16_t port = 18766;

    Tool echo;
    echo.Name = "echo";
    echo.Description = "Answers its arguments, with an image";
    echo.InputSchema = Schema().String("text", "Some text", true);
    echo.Handler = [](const Json& arguments, ToolDone done)
    {
        ToolResult result = ToolResult::Data(Json{ { "said", arguments["text"] } });
        result.AddImage("iVBORw0KGgo=", "image/png");
        done(std::move(result));
    };
    Tool fails;
    fails.Name = "fails";
    fails.Description = "A tool error";
    fails.Handler = [](const Json&, ToolDone done) { done(ToolResult::Error("it failed")); };
    Tool hidden;
    hidden.Name = "hidden";
    hidden.Description = "Needs execute";
    hidden.Access = NoxMcp::ToolAccess::Execute;
    hidden.Handler = [](const Json&, ToolDone done) { done(ToolResult::Text("ran")); };

    Settings settings;
    settings.Token = Token;
    settings.Port = port;
    settings.Access = NoxMcp::ToolAccess::Write;
    settings.ServerName = "nox-runtime";
    NoxMcp::McpServer server;
    std::string error;
    const bool started = server.Start(settings, { echo, fails, hidden }, error);
    CHECK(started, "a game's server listens on 127.0.0.1:{} {}", port, error);
    if (!started)
        return;
    std::atomic<bool> running{ true };
    std::thread game([&]()
    {
        while (running)
        {
            server.Pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    });

    const ClientReply list = CallServer(port, Token, "tools/list", Json::object(), 10);
    std::vector<std::string> names;
    for (const Json& tool : list.Result.value("tools", Json::array()))
        names.push_back(tool.value("name", std::string()));
    CHECK(list.Error.empty() && names == std::vector<std::string>({ "echo", "fails" }),
          "tools/list without initialize: the tools the access allows ({} tools; error '{}')", names.size(), list.Error);

    const ClientReply call = CallServer(port, Token, "tools/call", Json{ { "name", "echo" }, { "arguments", Json{ { "text", "hello" } } } }, 10);
    const ToolResult forwarded = ToolResultFromJson(call.Result);
    const Json said{ { "said", "hello" } };
    CHECK(call.Error.empty() && !forwarded.IsError && forwarded.Structured == said, "a call's structured answer comes back");
    bool hasImage = false;
    for (const Json& item : forwarded.Content)
        hasImage = hasImage || (item.value("type", std::string()) == "image" && item.value("mimeType", std::string()) == "image/png");
    CHECK(hasImage, "an image in the answer is forwarded as it came (a screenshot)");
    CHECK(forwarded.ToJson() == call.Result, "forwarded unchanged: the same result JSON");

    const ClientReply failed = CallServer(port, Token, "tools/call", Json{ { "name", "fails" } }, 10);
    CHECK(failed.Error.empty() && ToolResultFromJson(failed.Result).IsError, "a tool error is an answer (isError), not a transport error");
    const ClientReply badArguments = CallServer(port, Token, "tools/call", Json{ { "name", "echo" }, { "arguments", Json::object() } }, 10);
    CHECK(badArguments.Error.empty() && ToolResultFromJson(badArguments.Result).IsError, "missing arguments: the server's own check answers");
    const ClientReply refused = CallServer(port, Token, "tools/call", Json{ { "name", "hidden" } }, 10);
    CHECK(!refused.Error.empty() || ToolResultFromJson(refused.Result).IsError, "a tool above the granted access is refused: '{}'", refused.Error);
    const ClientReply wrongToken = CallServer(port, std::string(64, 'b'), "tools/list", Json::object(), 10);
    CHECK(wrongToken.Error.find("401") != std::string::npos, "a wrong token: HTTP 401 ('{}')", wrongToken.Error);
    const ClientReply unknown = CallServer(port, Token, "nothing/here", Json::object(), 10);
    CHECK(!unknown.Error.empty(), "an unknown method: the JSON-RPC error ('{}')", unknown.Error);

    // The probe the editor starts for each game it gives --mcp: answers Up once the server is there.
    auto up = ServerProbe::Start("test game", port, Token, 10.0);
    for (int wait = 0; wait < 200 && up->Get() == ServerProbe::State::Starting; ++wait)
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    CHECK(up->Get() == ServerProbe::State::Up && std::string(ToString(up->Get())) == "ready", "the probe finds a running server: {}",
          ToString(up->Get()));

    running = false;
    game.join();
    server.Stop();
    // Nothing on the port (an old NoxRuntime that ignores --mcp): Absent after the time-out; Cancel ends a probe quietly.
    auto absent = ServerProbe::Start("old game", port, Token, 1.0);
    for (int wait = 0; wait < 200 && absent->Get() == ServerProbe::State::Starting; ++wait)
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    CHECK(absent->Get() == ServerProbe::State::Absent && std::string(ToString(absent->Get())) == "not listening",
          "the probe reports a game that never opened its server: {}", ToString(absent->Get()));
    auto cancelled = ServerProbe::Start("stopped game", port, Token, 30.0);
    cancelled->Cancel();
    for (int wait = 0; wait < 200 && cancelled->Get() == ServerProbe::State::Starting; ++wait)
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    CHECK(cancelled->Get() == ServerProbe::State::Cancelled, "Cancel (Play stopped) ends a probe: {}", ToString(cancelled->Get()));
    const ClientReply closed = CallServer(port, Token, "tools/list", Json::object(), 2);
    CHECK(!closed.Error.empty() && closed.Error.find("no answer") != std::string::npos, "a game that is gone: '{}'", closed.Error);

    // The token file: made once (64 hex digits), the same on the next read (the editor and its games share it), new on rotate; the
    // folder gets its own .gitignore.
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "nox_mcp_token_test" / ".nox";
    std::error_code ignored;
    std::filesystem::remove_all(folder.parent_path(), ignored);
    std::string first, again, rotated;
    CHECK(Nox::Mcp::LoadOrCreateToken(folder, false, first) && first.size() == 64, "a token is made when there is none");
    CHECK(Nox::Mcp::LoadOrCreateToken(folder, false, again) && again == first, "read again: the same token");
    CHECK(Nox::Mcp::LoadOrCreateToken(folder, true, rotated) && rotated != first && rotated.size() == 64, "rotate: a new one");
    CHECK(std::filesystem::exists(folder / ".gitignore"), "the .nox folder carries its own .gitignore");
    CHECK(!Nox::Mcp::LoadOrCreateToken({}, false, again), "no folder (no project): no token");
    std::filesystem::remove_all(folder.parent_path(), ignored);
}
#endif

#ifdef NOX_TOOLS_TEST_MCP
// Component edits' JSON side (McpValidation): patches, checks against a component's example, what the engine stored differently.
#include <NoxMcp/McpValidation.h>

static void TestMcpValidation()
{
    using namespace Nox::Mcp;
    using namespace NoxMcp;
    SECTION("MCP component edits (JSON)");
    const Json light = Json::parse(R"({ "Color": [1, 1, 1], "Intensity": 10.0, "CastShadows": true, "Samples": 4, "Mode": "Realtime",
                                        "Mesh": "16531713622870338582", "Texture": "0", "Curve": [{ "Time": 0.0, "Value": 1.0 }],
                                        "Inner": { "Radius": 5.0 } })");

    CHECK(CheckAgainstExample(light, Json::parse(R"({ "Intensity": 3, "Color": [0.5, 0.2, 0.1] })")).empty(), "a whole number for a number, a vector of 3: fits");
    std::string problem = CheckAgainstExample(light, Json::parse(R"({ "Intensty": 3 })"));
    CHECK(problem.find("unknown field 'Intensty'") != std::string::npos && problem.find("Intensity") != std::string::npos,
          "a misspelled field: refused, the valid ones listed ({})", problem);
    CHECK(!CheckAgainstExample(light, Json::parse(R"({ "Color": [1, 1] })")).empty(), "a vector of another length: refused");
    CHECK(!CheckAgainstExample(light, Json::parse(R"({ "Color": [1, "a", 1] })")).empty(), "a vector with a word in it: refused");
    CHECK(!CheckAgainstExample(light, Json::parse(R"({ "CastShadows": 1 })")).empty(), "1 for a bool: refused");
    CHECK(CheckAgainstExample(Json::parse(R"({ "Intensity": 5 })"), Json::parse(R"({ "Intensity": 12.5 })")).empty(),
          "12.5 for a field the file wrote as 5 (5.0): fits (the file does not tell whole from fractional)");
    CHECK(!CheckAgainstExample(light, Json::parse(R"({ "Samples": "four" })")).empty(), "a word for a number: refused");
    problem = CheckAgainstExample(light, Json::parse(R"({ "Mesh": 16531713622870338582 })"));
    CHECK(problem.find("write it as a string") != std::string::npos, "an id as a JSON number: refused with how to write it ({})", problem);
    CHECK(CheckAgainstExample(light, Json::parse(R"({ "Mesh": "10922256994577822127", "Texture": "6087766411216149246" })")).empty(),
          "ids as digit strings, also into a field that was 0: fit");
    CHECK(CheckAgainstExample(light, Json::parse(R"({ "Mesh": "0" })")).empty(), "\"0\" clears an id");
    CHECK(CheckAgainstExample(Json::parse(R"({ "MeshHandle": 0, "Count": 3 })"), Json::parse(R"({ "MeshHandle": "16531713622870338582" })")).empty() &&
          !CheckAgainstExample(Json::parse(R"({ "MeshHandle": 0, "Count": 3 })"), Json::parse(R"({ "Count": "16531713622870338582" })")).empty(),
          "an unset reference (0) takes an id string; a field holding another number does not");
    CHECK(!CheckAgainstExample(light, Json::parse(R"({ "Inner": { "Radius": "big" } })")).empty(), "nested objects are checked");
    CHECK(!CheckAgainstExample(light, Json::parse(R"({ "Curve": [{ "Time": "x", "Value": 1 }] })")).empty() &&
          CheckAgainstExample(light, Json::parse(R"({ "Curve": [{ "Time": 0.5, "Value": 1 }, { "Time": 1, "Value": 0 }] })")).empty(),
          "list items are checked against the list's first item; a longer list fits");

    Json patched;
    problem = ApplyPatch(light, Json::parse(R"([{ "op": "replace", "path": "/Intensity", "value": 2.5 }, { "op": "replace", "path": "/Color/0", "value": 0.25 }])"), patched);
    CHECK(problem.empty() && patched["Intensity"] == 2.5 && patched["Color"][0] == 0.25 && patched["Samples"] == 4,
          "a patch: two fields changed, the rest as they were");
    CHECK(!ApplyPatch(light, Json::parse(R"([{ "op": "move", "from": "/A", "path": "/B" }])"), patched).empty(), "'move' is not allowed");
    CHECK(!ApplyPatch(light, Json::parse(R"([{ "op": "replace", "path": "/Missing", "value": 1 }])"), patched).empty(), "replacing a field that is not there fails");
    CHECK(!ApplyPatch(light, Json::parse(R"([{ "op": "test", "path": "/Samples", "value": 5 }])"), patched).empty(), "a failed 'test' stops the patch");
    CHECK(!ApplyPatch(light, Json::parse(R"([])"), patched).empty() && !ApplyPatch(light, Json::parse(R"([{ "op": "replace", "path": "Intensity", "value": 1 }])"), patched).empty(),
          "an empty patch and a path without '/' are refused");

    const Json stored = Json::parse(R"({ "Intensity": 100.0, "Color": [0.25, 1.0000001, 1], "Mode": "Realtime" })");
    const Json differences = Differences(Json::parse(R"({ "Intensity": 500, "Color": [0.25, 1, 1], "Mode": "Realtime" })"), stored);
    CHECK(differences.size() == 1 && differences[0]["path"] == "/Intensity" && differences[0]["stored"] == 100.0,
          "what the engine stored differently: only the clamped field ({})", differences.dump());

    const Json merged = Merge(Json::parse(R"({ "A": 1, "B": { "C": 2, "D": 3 } })"), Json::parse(R"({ "B": { "C": 9 }, "E": 4 })"));
    CHECK(merged == Json::parse(R"({ "A": 1, "B": { "C": 9, "D": 3 }, "E": 4 })"), "defaults merged under current values");
    // The serializer's YAML and back: kinds kept, ids as text, doubles with every digit.
    const char* yamlText = R"(TransformComponent:
  Translation: [123456.789012345, -10, 0.1]
  Rotation: [0, 1.5707964, 0]
  Scale: [1, 1, 1]
MeshComponent:
  MeshHandle: 16531713622870338582
  SubmeshIndex: 0
  CastShadows: true
ScriptComponent:
  Classes: [Facerun.NetPlayer]
  FieldOverrides:
    - Class: Facerun.NetPlayer
      Field: Speed
      Value: 200
)";
    const Json fromYaml = NodeToJson(YAML::Load(yamlText));
    CHECK(fromYaml["MeshComponent"]["MeshHandle"] == "16531713622870338582" && fromYaml["MeshComponent"]["CastShadows"] == true &&
          fromYaml["MeshComponent"]["SubmeshIndex"] == 0 && fromYaml["ScriptComponent"]["Classes"][0] == "Facerun.NetPlayer" &&
          fromYaml["ScriptComponent"]["FieldOverrides"][0]["Value"] == 200, "YAML to JSON: an id as text, a bool, numbers, lists of maps");
    YAML::Emitter emitter;
    emitter << JsonToYaml(fromYaml);
    const Json roundTrip = NodeToJson(YAML::Load(emitter.c_str()));
    CHECK(roundTrip == fromYaml, "JSON back to YAML and again: the same values");
    CHECK(YAML::Load(emitter.c_str())["TransformComponent"]["Translation"][0].as<double>() == 123456.789012345,
          "a double world position keeps every digit through the round trip");
    CHECK(ScalarToJson("Dynamic") == "Dynamic" && ScalarToJson("2.5") == 2.5 && ScalarToJson("false") == false && ScalarToJson("0") == 0,
          "scalars: an enum name stays text, numbers and booleans read as such");

    const Json schema = SchemaFromExample(light);
    CHECK(schema["Color"]["kind"] == "vector3" && schema["Mesh"]["kind"] == "id" && schema["Samples"]["kind"] == "number" &&
          schema["Intensity"]["kind"] == "number" && schema["Inner"]["kind"] == "object", "a schema from an example: kinds ({})", schema["Color"].dump());
}
#endif

#ifdef NOX_TOOLS_TEST_MCP
// inject_input's timing (McpInputPlayer): holds per frame, shared keys, motion spread over the time.
#include <NoxMcp/McpInputPlayer.h>
#include "McpInputAutomation.h"

static void TestMcpInputPlayer()
{
    using namespace Nox::Mcp;
    using namespace NoxMcp;
    SECTION("MCP inject_input timing");
    auto has = [](const std::vector<std::pair<int, bool>>& changes, int code, bool down)
    {
        return std::find(changes.begin(), changes.end(), std::make_pair(code, down)) != changes.end();
    };
    const double frame = 1.0 / 60.0;

    // A tap (no time): down for exactly one frame.
    {
        InputPlayer player;
        const uint64_t id = player.Add({ { 44 }, {}, 0.0f, 0.0f, 0.0f, 0.0 });
        InputPlayer::Frame first = player.Advance(0.0);
        CHECK(has(first.Keys, 44, true) && first.Finished.empty() && player.IsDown(44), "a tap: down in its first frame");
        InputPlayer::Frame second = player.Advance(frame);
        CHECK(has(second.Keys, 44, false) && second.Finished.size() == 1 && second.Finished[0] == id && player.Empty(),
              "a tap: released in the next frame, its call answered");
    }

    // W for 0.5 s with the mouse moving 300 px right: motion spread over the frames, all of it by the end.
    {
        InputPlayer player;
        player.Add({ { 26 }, {}, 300.0f, -60.0f, 0.0f, 0.5 });
        float movedX = 0.0f, movedY = 0.0f;
        int framesDown = 0;
        bool released = false;
        double now = 10.0;
        for (int i = 0; i < 100 && !released; ++i, now += frame)
        {
            InputPlayer::Frame step = player.Advance(now);
            movedX += step.MoveX;
            movedY += step.MoveY;
            released = has(step.Keys, 26, false);
            if (!released)
                ++framesDown;
            if (i == 10)
                CHECK(std::abs(movedX - 300.0f * 10.0f / 30.0f) < 0.5f, "motion follows the time: {:.1f} px after a third", movedX);
        }
        CHECK(released && framesDown >= 30 && framesDown <= 31, "W held for 0.5 s at 60 Hz: {} frames", framesDown);
        CHECK(std::abs(movedX - 300.0f) < 1e-3f && std::abs(movedY + 60.0f) < 1e-3f, "all the motion arrives: {:.3f}, {:.3f}", movedX, movedY);
    }

    // Two holds sharing a key: it stays down until both let go; a slow frame still delivers the rest of the motion.
    {
        InputPlayer player;
        player.Add({ { 26 }, {}, 0.0f, 0.0f, 0.0f, 1.0 });       // W for 1 s
        player.Add({ { 26, 44 }, { 1 }, 0.0f, 0.0f, 4.0f, 0.2 }); // W + Space + left button for 0.2 s, 4 notches
        InputPlayer::Frame start = player.Advance(0.0);
        CHECK(has(start.Keys, 26, true) && has(start.Keys, 44, true) && has(start.Buttons, 1, true) &&
              std::count_if(start.Keys.begin(), start.Keys.end(), [](const auto& c) { return c.first == 26; }) == 1,
              "shared key: one press for both holds");
        InputPlayer::Frame late = player.Advance(0.5); // (one slow frame past the short hold's end)
        CHECK(has(late.Keys, 44, false) && has(late.Buttons, 1, false) && !has(late.Keys, 26, false) && player.IsDown(26) &&
              std::abs(late.Scroll - 4.0f) < 1e-4f && late.Finished.size() == 1,
              "the short hold lets go of its own keys (all 4 notches), W stays down for the other");
        InputPlayer::Frame end = player.Advance(1.0);
        CHECK(has(end.Keys, 26, false) && player.Empty(), "W released when the last hold ends");
    }

    // A sequence: holds with delays start after them, each for its own time.
    {
        InputPlayer player;
        InputPlayer::Hold click, key;
        click.Buttons = { 1 };
        click.Duration = 0.1;
        click.HasPosition = true;
        click.X = 0.25f;
        click.Y = 0.75f;
        click.Text = "Ann";
        key.Keys = { 26 };
        key.Duration = 0.2;
        key.Delay = 0.5;
        const uint64_t first = player.Add(click), second = player.Add(key);
        double clickEnd = -1.0, keyStart = -1.0, keyEnd = -1.0;
        int positioned = 0;
        std::string typed;
        std::vector<uint64_t> finished;
        for (int i = 0; i < 60; ++i)
        {
            const InputPlayer::Frame step = player.Advance(100.0 + i * frame);
            positioned += step.HasPosition && step.X == 0.25f && step.Y == 0.75f;
            typed += step.Text;
            if (has(step.Buttons, 1, false)) clickEnd = i * frame;
            if (has(step.Keys, 26, true)) keyStart = i * frame;
            if (has(step.Keys, 26, false)) keyEnd = i * frame;
            finished.insert(finished.end(), step.Finished.begin(), step.Finished.end());
        }
        CHECK(std::abs(clickEnd - 0.1) < 0.02 && std::abs(keyStart - 0.5) < 0.02 && std::abs(keyEnd - 0.7) < 0.02,
              "a sequence: the click ends at {:.2f} s, the key goes down at {:.2f} s and up at {:.2f} s", clickEnd, keyStart, keyEnd);
        CHECK(positioned >= 6 && positioned <= 7, "the cursor is held as long as the click: {} frames", positioned);
        CHECK(typed == "Ann", "text is typed once");
        CHECK(finished == std::vector<uint64_t>({ first, second }) && player.Empty(), "both holds are answered, in order");
    }

    // Two positions at once: the one that started last holds the cursor; then the first has it back.
    {
        InputPlayer player;
        InputPlayer::Hold aim, click;
        aim.HasPosition = click.HasPosition = true;
        aim.X = 0.1f;
        click.X = 0.9f;
        aim.Duration = 1.0;
        click.Duration = 0.2;
        click.Delay = 0.5;
        player.Add(aim);
        player.Add(click);
        const float before = player.Advance(0.0).X, during = player.Advance(0.6).X, after = player.Advance(0.9).X;
        CHECK(before == 0.1f && during == 0.9f && after == 0.1f, "two cursor holds: {} {} {}", before, during, after);
        CHECK(!player.Advance(1.1).HasPosition && player.Empty(), "nobody holds the cursor at the end");
    }

    // Clear (Play ended): everything down comes back as a release; every hold is finished.
    {
        InputPlayer player;
        player.Add({ { 4, 7 }, { 3 }, 0.0f, 0.0f, 0.0f, 5.0 });
        player.Add({ { 22 }, {}, 0.0f, 0.0f, 0.0f, 5.0 }); // (not started yet: nothing to release)
        player.Advance(0.0);
        player.Add({ { 26 }, {}, 0.0f, 0.0f, 0.0f, 5.0 });
        InputPlayer::Frame cleared = player.Clear();
        CHECK(has(cleared.Keys, 4, false) && has(cleared.Keys, 7, false) && has(cleared.Keys, 22, false) && has(cleared.Buttons, 3, false) &&
              !has(cleared.Keys, 26, false) && cleared.Finished.size() == 3 && player.Empty(),
              "clear: the started holds' keys released, all three holds finished");
    }

    // inject_input's arguments: the cursor in pixels or parts of the view, sequences, what is wrong named.
    {
        const glm::vec2 view(1600.0f, 900.0f);
        std::vector<InputPlayer::Hold> holds;
        double seconds = 0.0;
        std::string error;
        auto parse = [&](const char* text)
        {
            error.clear();
            return ParseInput(Json::parse(text), view, holds, seconds, error);
        };
        CHECK(parse(R"({ "mouse_position": [400, 450], "mouse_buttons": ["left"], "duration": 0.5 })") && holds.size() == 1 && holds[0].HasPosition &&
              holds[0].X == 0.25f && holds[0].Y == 0.5f && holds[0].Buttons == std::vector<int>({ 1 }) && seconds == 0.5, "a click at pixels: {}", error);
        CHECK(parse(R"({ "mouse_position": [0.5, 1] })") && holds[0].X == 0.5f && holds[0].Y == 1.0f && holds[0].Duration == 0.1, "a place as parts of the view");
        CHECK(!parse(R"({ "mouse_position": [1700, 20] })") && error.find("1600 x 900") != std::string::npos, "outside the view: {}", error);
        CHECK(!parse(R"({ "mouse_position": [1] })") && !parse(R"({ "keys": ["Banana"] })") && !parse(R"({ "duration": 1 })"), "wrong arguments are refused");

        CHECK(parse(R"({ "keys": ["W"], "sequence": [ { "mouse_position": [160, 90], "mouse_buttons": ["left"] },
                         { "wait": 0.4, "keys": ["E"], "duration": 0.2 }, { "at": 2, "mouse_position": [0.9, 0.9], "duration": 1 } ] })"), "a sequence: {}", error);
        const auto step = [&](auto&& matches) { return std::ranges::find_if(holds, matches); };
        const auto key = step([](const auto& hold) { return !hold.Keys.empty() && hold.Delay > 0.0; });
        const auto cursor = step([](const auto& hold) { return hold.HasPosition && hold.Buttons.empty() && hold.X == 0.1f; });
        CHECK(seconds == 3.0 && holds[0].Keys.size() == 1 && holds[0].Duration == 3.0, "what stands beside the sequence is held all along: {} s", seconds);
        CHECK(key != holds.end() && std::abs(key->Delay - 0.5) < 1e-9 && key->Duration == 0.2, "a step starts 'wait' after the one before it");
        CHECK(cursor != holds.end() && cursor->Delay == 0.0 && cursor->Duration == 2.0, "the cursor stays until the next step that moves it");
        CHECK(!parse(R"({ "sequence": [ { "keys": ["E"] }, { "keys": ["Q", 3] } ] })") && error.find("step 2") != std::string::npos, "the wrong step is named: {}", error);
        CHECK(!parse(R"({ "sequence": [ { "keys": ["E"], "duration": 40 }, { "keys": ["E"], "duration": 20 } ] })"), "longer than a call may take: {}", error);
    }

    // The tool schemas: number and list arguments are checked.
    {
        const Json schema = Schema().Number("duration", "", false, 0.0, 10.0).Array("keys", "", "string").Build();
        CHECK(Protocol::Validate(schema, Json::parse(R"({ "duration": 0.25, "keys": ["W", "Space"] })")).empty(), "a number and a list of strings fit");
        CHECK(!Protocol::Validate(schema, Json::parse(R"({ "duration": 11 })")).empty() &&
              !Protocol::Validate(schema, Json::parse(R"({ "keys": ["W", 3] })")).empty() &&
              !Protocol::Validate(schema, Json::parse(R"({ "keys": "W" })")).empty(),
              "refused: a number over its maximum, a list with a number in it, a word for a list");
    }
}
#endif

#ifdef NOX_TOOLS_TEST_MCP
// build_scripts' errors as data (ScriptDiagnostics) and materials as JSON (McpMaterial).
#include "McpMaterial.h"
#include "NoxCore/Asset/MaterialSerializer.h"
#include <fstream>
#include "ScriptDiagnostics.h"

static void TestMcpAssets()
{
    using namespace Nox;
    using namespace Nox::Mcp;
    using namespace NoxMcp;
    SECTION("MCP scripts and materials");

    // dotnet build output (quiet): errors in place and again in the summary, a warning, a project-wide error, noise.
    const char* output =
        "  Determining projects to restore...\r\n"
        "C:\\Game\\Assets\\Scripts\\Source\\Player.cs(12,5): error CS1002: ; expected [C:\\Game\\Assets\\Scripts\\Game.csproj]\r\n"
        "C:\\Game\\Assets\\Scripts\\Source\\Door.cs(40,13,40,20): warning CS0168: The variable 'e' is declared but never used [C:\\Game\\Assets\\Scripts\\Game.csproj]\r\n"
        "C:\\Game\\Assets\\Scripts\\Game.csproj : error NU1101: Unable to find package Foo. [C:\\Game\\Assets\\Scripts\\Game.csproj]\r\n"
        "MSBUILD : error MSB1009: Project file does not exist.\r\n"
        "\r\n"
        "Build FAILED.\r\n"
        "C:\\Game\\Assets\\Scripts\\Source\\Player.cs(12,5): error CS1002: ; expected [C:\\Game\\Assets\\Scripts\\Game.csproj]\r\n"
        "    1 Warning(s)\r\n"
        "    3 Error(s)\r\n";
    const std::vector<ScriptDiagnostic> diagnostics = ParseScriptBuildOutput(output);
    CHECK(diagnostics.size() == 4, "4 messages, the repeated one once ({})", diagnostics.size());
    if (diagnostics.size() == 4)
    {
        CHECK(diagnostics[0].Severity == "error" && diagnostics[0].Code == "CS1002" && diagnostics[0].Line == 12 && diagnostics[0].Column == 5 &&
              diagnostics[0].File == "C:\\Game\\Assets\\Scripts\\Source\\Player.cs" && diagnostics[0].Message == "; expected",
              "an error: file, line, column, code, message without the project ('{}')", diagnostics[0].Message);
        CHECK(diagnostics[1].Severity == "warning" && diagnostics[1].Code == "CS0168" && diagnostics[1].Line == 40 && diagnostics[1].Column == 13,
              "a warning with an end position: line and column kept");
        CHECK(diagnostics[2].Code == "NU1101" && diagnostics[2].Line == 0 && diagnostics[2].File == "C:\\Game\\Assets\\Scripts\\Game.csproj",
              "a project-wide error: the project file, no line");
        CHECK(diagnostics[3].Code == "MSB1009" && diagnostics[3].File.empty(), "an MSBuild error: no file");
    }
    CHECK(ParseScriptBuildOutput("Build succeeded.\n    0 Warning(s)\n    0 Error(s)\n").empty(), "a clean build: no messages");

    // Materials: every field to JSON and back.
    MaterialData material;
    material.Name = "Brick";
    material.BaseColorFactor = glm::vec4(0.8f, 0.2f, 0.1f, 1.0f);
    material.RoughnessFactor = 0.35f;
    material.BaseColorTexturePath = "Textures/brick.png";
    material.Mode = AlphaMode::Mask;
    material.ClearcoatFactor = 0.5f;
    material.ClearcoatTexture = { "Textures/coat.png", 1 };
    material.UVChannels[1].Scale = glm::vec2(4.0f, 2.0f);
    const Json json = MaterialToJson(material);
    CHECK(json["BaseColorFactor"].size() == 4 && json["Mode"] == "Mask" && json["ClearcoatTexture"]["Set"] == 1 && json["UVChannels"].size() == 4 &&
          json["UVChannels"][1]["Scale"][0] == 4.0f, "a material as JSON: vectors, the alpha mode by name, a lobe texture, the UV channels");
    MaterialData back;
    CHECK(MaterialFromJson(json, back).empty() && MaterialToJson(back) == json, "JSON back to the material: the same values");
    CHECK(CheckAgainstExample(MaterialToJson(MaterialData{}), Json::parse(R"({ "RoughnessFactor": 0.2, "EmissiveFactor": [1, 0.5, 0] })")).empty(),
          "values checked against a default material: fit");
    CHECK(!CheckAgainstExample(MaterialToJson(MaterialData{}), Json::parse(R"({ "Roughness": 0.2 })")).empty() &&
          !CheckAgainstExample(MaterialToJson(MaterialData{}), Json::parse(R"({ "BaseColorFactor": [1, 0, 0] })")).empty(),
          "refused: a misspelled field, a color with 3 numbers for 4");
    MaterialData kept = material;
    CHECK(!MaterialFromJson(Json::parse(R"({ "RoughnessFactor": 0.9, "Mode": "Glass" })"), kept).empty() && kept.RoughnessFactor == 0.35f,
          "an unknown alpha mode: refused, and nothing of the call applied");
    CHECK(!MaterialFromJson(Json::parse(R"({ "UVChannels": [{}, { "Source": 3 }] })"), kept).empty(), "a UV channel reading UV set 3: refused");
    const auto textures = MaterialTexturePaths(material);
    CHECK(textures.size() == 2 && std::any_of(textures.begin(), textures.end(), [](const auto& t) { return t.first == "ClearcoatTexture/Path" && t.second == "Textures/coat.png"; }),
          "the texture paths a material names, with their fields ({})", textures.size());

    // The shading model (Default Lit / Unlit / Toon) and the toon settings: by name in JSON, the old Unlit flag still read, and in .nmat
    // files ("NMA4"; an "NMA3" file reads with the defaults).
    MaterialData toon = material;
    toon.ShadingModel = MaterialShadingModel::Toon;
    toon.ToonBands = 3;
    toon.ToonRimIntensity = 1.5f;
    toon.ToonRampTexture = { "Textures/ramp.png", 0 };
    const Json toonJson = MaterialToJson(toon);
    MaterialData toonBack;
    CHECK(toonJson["ShadingModel"] == "Toon" && toonJson["ToonBands"] == 3 && MaterialFromJson(toonJson, toonBack).empty() &&
          MaterialToJson(toonBack) == toonJson, "the Toon shading model and its settings as JSON and back");
    MaterialData unlitAlias;
    CHECK(MaterialFromJson(Json::parse(R"({ "Unlit": true })"), unlitAlias).empty() && unlitAlias.ShadingModel == MaterialShadingModel::Unlit,
          "the old 'Unlit': true still sets the Unlit shading model");
    MaterialData badModel = toon;
    CHECK(!MaterialFromJson(Json::parse(R"({ "ShadingModel": "Cel" })"), badModel).empty() && badModel.ShadingModel == MaterialShadingModel::Toon,
          "an unknown shading model: refused");
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "nox_material_test";
    std::filesystem::create_directories(folder);
    MaterialData fromFile;
    CHECK(MaterialSerializer::Serialize(folder / "Toon.nmat", toon) && MaterialSerializer::Deserialize(folder / "Toon.nmat", fromFile) &&
          MaterialToJson(fromFile) == toonJson, "a toon material through a .nmat file: every field back");
    {
        // An "NMA3" file (before the shading settings): the same fields up to the lobes, the toon settings at their defaults; its
        // shading-model byte (the old Unlit flag) is read as before.
        std::ofstream old(folder / "Old.nmat", std::ios::binary | std::ios::trunc);
        old.write("NMA3", 4);
        MaterialData oldUnlit = material;
        oldUnlit.ShadingModel = MaterialShadingModel::Unlit;
        MaterialSerializer::WriteFields(old, oldUnlit);
    }
    MaterialData oldRead;
    oldRead.ToonBands = 7;
    const bool oldOk = MaterialSerializer::Deserialize(folder / "Old.nmat", oldRead);
    CHECK(oldOk && oldRead.ShadingModel == MaterialShadingModel::Unlit && oldRead.RoughnessFactor == 0.35f && oldRead.ToonBands == 7,
          "an NMA3 .nmat still loads (Unlit kept, the toon settings untouched)");

    // Custom Lit (stylized step 3): the shading model, its Material Shader, parameters and textures by name in JSON and in .nmat files
    // ("NMA5"; an "NMA4" file reads with the Custom Lit settings at their defaults).
    MaterialData custom = material;
    custom.ShadingModel = MaterialShadingModel::CustomLit;
    custom.CustomShader = "Shaders/Hatching.slang";
    custom.CustomParameters[1] = glm::vec4(0.5f, 0.25f, 1.0f, 2.0f);
    custom.CustomTexture1 = { "Textures/hatch.png", 0 };
    const Json customJson = MaterialToJson(custom);
    MaterialData customBack;
    CHECK(customJson["ShadingModel"] == "CustomLit" && customJson["CustomShader"] == "Shaders/Hatching.slang" && customJson["CustomParameters"].size() == 4 &&
          customJson["CustomParameters"][1][3] == 2.0f && MaterialFromJson(customJson, customBack).empty() && MaterialToJson(customBack) == customJson,
          "the Custom Lit shading model, its Material Shader, parameters and textures as JSON and back");
    MaterialData partial = custom;
    CHECK(MaterialFromJson(Json::parse(R"({ "CustomParameters": [[1, 0, 0, 1]] })"), partial).empty() && partial.CustomParameters[0] == glm::vec4(1, 0, 0, 1) &&
          partial.CustomParameters[1] == custom.CustomParameters[1], "CustomParameters: a shorter list sets the first ones, the rest kept");
    CHECK(!MaterialFromJson(Json::parse(R"({ "CustomParameters": [[1, 0, 0]] })"), partial).empty() &&
          !MaterialFromJson(Json::parse(R"({ "CustomParameters": [[0,0,0,0],[0,0,0,0],[0,0,0,0],[0,0,0,0],[0,0,0,0]] })"), partial).empty(),
          "refused: a parameter of 3 numbers, five parameters");
    MaterialData customFile;
    CHECK(MaterialSerializer::Serialize(folder / "Custom.nmat", custom) && MaterialSerializer::Deserialize(folder / "Custom.nmat", customFile) &&
          MaterialToJson(customFile) == customJson, "a Custom Lit material through a .nmat file (NMA5): every field back");
    {
        // An "NMA4" file (toon settings, no Custom Lit ones): what follows the toon settings is not read.
        std::ofstream old(folder / "Toon4.nmat", std::ios::binary | std::ios::trunc);
        old.write("NMA4", 4);
        MaterialSerializer::WriteFields(old, toon);
        MaterialSerializer::WriteShadingFields(old, toon);
    }
    MaterialData toonRead;
    toonRead.CustomShader = "kept.slang";
    const bool toonReadOk = MaterialSerializer::Deserialize(folder / "Toon4.nmat", toonRead);
    CHECK(toonReadOk && toonRead.ShadingModel == MaterialShadingModel::Toon && toonRead.ToonBands == 3 && toonRead.CustomShader == "kept.slang",
          "an NMA4 .nmat still loads (toon settings read, the Custom Lit ones untouched)");

    // A material graph (stylized step 4a): the graph's path and the material's parameter values by name -- numbers, vectors, textures --
    // in JSON and in .nmat files ("NMA6"; an "NMA5" file reads without them).
    MaterialData graphMaterial = custom;
    graphMaterial.SurfaceGraph = "Graphs/Lava.nmatgraph";
    graphMaterial.GraphParameters = { { "Glow", false, glm::vec4(2.5f, 0.0f, 0.0f, 0.0f), {} },
                                      { "Tint", false, glm::vec4(1.0f, 0.5f, 0.25f, 1.0f), {} },
                                      { "Albedo", true, glm::vec4(0.0f), "Textures/lava.png" } };
    const Json graphJson = MaterialToJson(graphMaterial);
    MaterialData graphBack;
    CHECK(graphJson["SurfaceGraph"] == "Graphs/Lava.nmatgraph" && graphJson["GraphParameters"]["Albedo"] == "Textures/lava.png" &&
          graphJson["GraphParameters"]["Tint"][1] == 0.5f && MaterialFromJson(graphJson, graphBack).empty() && MaterialToJson(graphBack) == graphJson,
          "a material graph and its parameter values (vector, texture) as JSON and back");
    MaterialData graphPartial = graphMaterial;
    CHECK(MaterialFromJson(Json::parse(R"({ "GraphParameters": { "Glow": 4 } })"), graphPartial).empty() && graphPartial.GraphParameters.size() == 1 &&
          graphPartial.GraphParameters[0].Value.x == 4.0f && !graphPartial.GraphParameters[0].IsTexture,
          "GraphParameters: a plain number is a scalar's value; the list is replaced (a name left out takes the graph's default)");
    CHECK(!MaterialFromJson(Json::parse(R"({ "GraphParameters": [1, 2] })"), graphPartial).empty() &&
          !MaterialFromJson(Json::parse(R"({ "GraphParameters": { "Tint": [1, 2, 3] } })"), graphPartial).empty(),
          "refused: GraphParameters as a list, a vector of 3 numbers");
    MaterialData graphFile;
    CHECK(MaterialSerializer::Serialize(folder / "Graph.nmat", graphMaterial) && MaterialSerializer::Deserialize(folder / "Graph.nmat", graphFile) &&
          MaterialToJson(graphFile) == graphJson, "a material graph material through a .nmat file (NMA6): every field back");
    {
        // An "NMA5" file (Custom Lit settings, no graph): what follows them is not read.
        std::ofstream old(folder / "Custom5.nmat", std::ios::binary | std::ios::trunc);
        old.write("NMA5", 4);
        MaterialSerializer::WriteFields(old, graphMaterial);
        MaterialSerializer::WriteShadingFields(old, graphMaterial);
    }
    MaterialData customRead;
    customRead.SurfaceGraph = "kept.nmatgraph";
    const bool customReadOk = MaterialSerializer::Deserialize(folder / "Custom5.nmat", customRead);
    CHECK(customReadOk && customRead.CustomShader == "Shaders/Hatching.slang" && customRead.SurfaceGraph == "kept.nmatgraph" &&
          customRead.GraphParameters.empty(), "an NMA5 .nmat still loads (Custom Lit settings read, the graph untouched)");
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
#endif

#ifdef NOX_TOOLS_TEST_MCP
// Fields the scene file leaves out while unset (MaterialComponent's MaterialAssets, a joint axis's drive, MeshComponent's MorphWeights):
// the component's sample (as the serializer writes it) merged under its defaults and current values.
static void TestMcpComponentShapes()
{
    using namespace Nox::Mcp;
    using namespace NoxMcp;
    SECTION("MCP components with fields written only when set");

    // MaterialComponent: defaults write nothing; the sample (asset fixed back to 0, as SampleFixes does) gives the fields.
    const Json materialDefaults = Json::object();
    const Json materialSample = Json::parse(R"({ "MaterialAssets": [0], "Parameters": [{ "Name": "Base Color", "Value": [1, 1, 1, 1], "Slot": 0 }] })");
    const Json materialShape = MergeExample(materialSample, materialDefaults);
    CHECK(!CheckAgainstExample(materialDefaults, Json::parse(R"({ "MaterialAssets": ["15793823495927804249"] })")).empty(),
          "the old way (defaults only): MaterialAssets is an unknown field -- the bug the user found");
    CHECK(CheckAgainstExample(materialShape, Json::parse(R"({ "MaterialAssets": ["15793823495927804249", "0"] })")).empty(),
          "with the sample: MaterialAssets takes material ids, and 0 (the mesh's own) for a slot");
    CHECK(!CheckAgainstExample(materialShape, Json::parse(R"({ "MaterialAssets": [15793823495927804249] })")).empty(),
          "an id as a JSON number in the list: refused (it would lose digits)");
    CHECK(CheckAgainstExample(materialShape, Json::parse(R"({ "Parameters": [{ "Name": "Roughness", "Value": [0.2, 0, 0, 0] }] })")).empty() &&
          !CheckAgainstExample(materialShape, Json::parse(R"({ "Parameters": [{ "Name": "Roughness", "Strength": 1 }] })")).empty(),
          "list items checked against the sample's item: a parameter fits, a misspelled field in one does not");

    // A joint's axes: the sample's first axis has the drive fields; the current axes (no drive) must not hide them.
    const Json jointSample = Json::parse(R"({ "Axes": [{ "Motion": 0, "Min": 0, "Max": 0, "LimitStiffness": 0, "LimitDamping": 0,
                                             "DrivePosition": 0, "DriveVelocity": 0, "DriveStiffness": 0, "DriveDamping": 0, "DriveMaxForce": 0 }] })");
    const Json jointCurrent = Json::parse(R"({ "Axes": [{ "Motion": 2, "Min": -1, "Max": 1, "LimitStiffness": 0, "LimitDamping": 0 },
                                             { "Motion": 0, "Min": 0, "Max": 0 }] })");
    const Json jointExample = MergeExample(jointSample, jointCurrent);
    CHECK(jointExample["Axes"][0].contains("DriveStiffness") && jointExample["Axes"][0]["Motion"] == 2 && jointExample["Axes"].size() == 2,
          "MergeExample keeps the drive fields in the item shape, the current values and the current length");
    CHECK(Merge(jointSample, jointCurrent)["Axes"][0].contains("DriveStiffness") == false,
          "(plain Merge would have dropped them: why MergeExample exists)");
    CHECK(CheckAgainstExample(jointExample, Json::parse(R"({ "Axes": [{ "Motion": 2, "DriveStiffness": 50 }, { "Motion": 0 }] })")).empty(),
          "a drive set on an axis: fits");

    // MeshComponent's MorphWeights: a map of any target name.
    const Json meshShape = Json::parse(R"({ "MeshHandle": 0, "SubmeshIndex": 0, "SubmeshCount": 1, "MorphWeights": { "*": 1.0 } })");
    CHECK(CheckAgainstExample(meshShape, Json::parse(R"({ "MorphWeights": { "Smile": 0.5, "Blink": 1 } })")).empty(),
          "a map: weights under any target name");
    CHECK(!CheckAgainstExample(meshShape, Json::parse(R"({ "MorphWeights": { "Smile": "half" } })")).empty() &&
          !CheckAgainstExample(meshShape, Json::parse(R"({ "MorphWeights": { "*": 1 } })")).empty(),
          "a map's values are checked; '*' itself is not a name");

    // A value whose kind varies (an audio graph parameter: bool, number, vector, text): null in the shape takes any.
    const Json audioShape = Json::parse(R"({ "Volume": 1, "GraphParameters": [{ "Name": "", "Value": null }] })");
    CHECK(CheckAgainstExample(audioShape, Json::parse(R"({ "GraphParameters": [{ "Name": "Speed", "Value": 2.5 }, { "Name": "On", "Value": true }] })")).empty(),
          "a value of any kind fits where the shape has null");

    // The schema: maps, lists of objects with their items, any.
    const Json schema = SchemaFromExample(MergeExample(Json::parse(R"({ "MorphWeights": { "*": 1.0 }, "Parameters": [{ "Name": "", "Value": null }] })"), Json::object()));
    CHECK(schema["MorphWeights"]["kind"] == "map" && schema["MorphWeights"]["values"]["kind"] == "number" && schema["Parameters"]["kind"] == "list" &&
          schema["Parameters"]["items"]["kind"] == "object" && schema["Parameters"]["items"]["fields"]["Value"]["kind"] == "any",
          "the schema shows a map, a list's item fields and an any-value field ({})", schema.dump());
}
#endif

#ifdef NOX_TOOLS_TEST_MCP
// Graphs as JSON (McpGraph): node types of a test domain, pins by name, typed properties, states, every refusal.
#include "McpGraph.h"
#include "NoxCore/NodeGraph/NodeType.h"

static void TestMcpGraphs()
{
    using namespace Nox;
    using namespace Nox::Mcp;
    using namespace NoxMcp;
    SECTION("MCP graphs as JSON");
    const std::string domain = "McpTestGraph";
    auto add = [&](NodeTypeDesc desc) { desc.Domain = domain; NodeTypeRegistry::Register(std::move(desc)); };
    { NodeTypeDesc d; d.TypeName = "Output"; d.Category = "Output"; d.Inputs = { { "Pose", "Pose" } }; add(d); }
    { NodeTypeDesc d; d.TypeName = "Clip"; d.Category = "Sources"; d.Outputs = { { "Pose", "Pose" } };
      d.DefaultProperties = { { "Clip", uint64_t(0) }, { "Loop", true }, { "Speed", 1.0f } }; add(d); }
    { NodeTypeDesc d; d.TypeName = "Blend"; d.Category = "Blending"; d.Inputs = { { "PoseA", "Pose" }, { "PoseB", "Pose" }, { "Alpha", "Float" } };
      d.Outputs = { { "Pose", "Pose" } }; d.DefaultProperties = { { "Alpha", 0.5f } }; add(d); }
    { NodeTypeDesc d; d.TypeName = "Mix"; d.Category = "Blending"; d.Outputs = { { "Pose", "Pose" } }; d.VariableInputs = { { "In", "Pose" }, { "Gain", "Float" } };
      d.VariableInputLiterals = { { "Gain", 1.0f } }; d.MinVariableInputs = 2; add(d); }
    { NodeTypeDesc d; d.TypeName = "Machine"; d.Category = "State Machines"; d.Outputs = { { "Pose", "Pose" } }; d.OwnsSubGraphs = true; add(d); }

    const Json source = Json::parse(R"({
        "parameters": [ { "name": "Speed", "type": "Float", "default": 0.0 }, { "name": "Jump", "type": "Trigger" } ],
        "outputNode": 1,
        "nodes": [ { "id": 1, "type": "Output", "position": [400, 0] },
                   { "id": 2, "type": "Clip", "properties": { "Clip": "17644891489966042489", "Loop": false } },
                   { "id": 3, "type": "Blend" },
                   { "id": 4, "type": "Mix", "properties": { "InputCount": 3 } },
                   { "id": 5, "type": "Machine",
                     "states": [ { "id": 1, "name": "Idle", "graph": { "outputNode": 10, "nodes": [ { "id": 10, "type": "Output" }, { "id": 11, "type": "Clip" } ],
                                                                         "links": [ { "from": { "node": 11, "pin": "Pose" }, "to": { "node": 10, "pin": "Pose" } } ] } },
                                 { "id": 2, "name": "Run", "graph": { "outputNode": 20, "nodes": [ { "id": 20, "type": "Output" } ] } } ],
                     "transitions": [ { "from": 1, "to": 2, "duration": 0.3, "rules": [ { "parameter": "Speed", "compare": "Greater", "value": 1.5 } ] } ] } ],
        "links": [ { "from": { "node": 2, "pin": "Pose" }, "to": { "node": 3, "pin": "PoseA" } },
                   { "from": { "node": 3, "pin": "Pose" }, "to": { "node": 1, "pin": "Pose" } },
                   { "from": { "node": 2, "pin": "Pose" }, "to": { "node": 4, "pin": "In 2" } } ] })");
    NodeGraph graph;
    const std::string problem = GraphFromJson(source, domain, graph);
    CHECK(problem.empty(), "a graph with parameters, typed properties, a variable pin group and a state machine reads ('{}')", problem);
    if (problem.empty())
    {
        const GraphNode& clip = graph.Nodes[1];
        CHECK(std::get<uint64_t>(clip.Properties.at("Clip")) == 17644891489966042489ull && std::get<bool>(clip.Properties.at("Loop")) == false &&
              std::get<float>(clip.Properties.at("Speed")) == 1.0f, "properties typed by the node type: an asset id, a bool, a default kept");
        CHECK(std::get<float>(graph.Nodes[3].Properties.at("Gain 2")) == 1.0f, "a third variable group's literal seeded as the editor does");
        CHECK(graph.Links[2].ToPin == 4 && graph.Links[0].ToPin == 0, "pins by name: \"In 2\" is input 4 (In 0, Gain 0, In 1, Gain 1, In 2)");
        CHECK(graph.Parameters.size() == 2 && graph.Parameters[1].IsTrigger && graph.NextNodeId == 6 && graph.OutputNode == 1,
              "parameters (a trigger), the next node id, the output node");
        CHECK(graph.Nodes[4].SubGraphs.size() == 2 && graph.Nodes[4].SubGraphs[0].Graph.Links.size() == 1 &&
              graph.Nodes[4].Transitions[0].Rules[0].Compare == TransitionCompare::Greater && graph.Nodes[4].Transitions[0].Duration == 0.3f,
              "a state machine: states with their graphs, a transition with its rule");
        const Json back = GraphToJson(graph);
        NodeGraph again;
        CHECK(GraphFromJson(back, domain, again).empty() && GraphToJson(again) == back, "to JSON and back: the same graph");
        CHECK(back["links"][2]["to"]["pin"] == "In 2" && back["nodes"][1]["properties"]["Clip"] == "17644891489966042489",
              "JSON names pins and writes ids as digit strings");

        // A node keeps the properties left out (as it was), a new one gets its type's defaults.
        Json changed = back;
        changed["nodes"][1]["properties"] = Json::object({ { "Speed", 2.0 } });
        NodeGraph edited;
        CHECK(GraphFromJson(changed, domain, edited, &graph).empty() && std::get<bool>(edited.Nodes[1].Properties.at("Loop")) == false &&
              std::get<float>(edited.Nodes[1].Properties.at("Speed")) == 2.0f, "a property left out keeps its value; the one given changes");
    }

    auto refused = [&](const char* what, auto change)
    {
        Json bad = source;
        change(bad);
        NodeGraph out;
        const std::string reason = GraphFromJson(bad, domain, out);
        CHECK(!reason.empty(), "refused: {} ('{}')", what, reason);
    };
    refused("an unknown node type", [](Json& g) { g["nodes"][2]["type"] = "Blender"; });
    refused("a pin name the node does not have", [](Json& g) { g["links"][0]["to"]["pin"] = "PoseC"; });
    refused("a link to a node that is not there", [](Json& g) { g["links"][1]["to"]["node"] = 99; });
    refused("two links into one input", [](Json& g) { g["links"].push_back(Json::parse(R"({ "from": { "node": 3, "pin": "Pose" }, "to": { "node": 3, "pin": "PoseA" } })")); });
    refused("a bool property given a number", [](Json& g) { g["nodes"][1]["properties"]["Loop"] = 1; });
    refused("an asset id as a JSON number", [](Json& g) { g["nodes"][1]["properties"]["Clip"] = 17644891489966042489ull; });
    refused("two nodes with one id", [](Json& g) { g["nodes"][2]["id"] = 2; });
    refused("an output node that is not there", [](Json& g) { g["outputNode"] = 42; });
    refused("a transition to a state that is not there", [](Json& g) { g["nodes"][4]["transitions"][0]["to"] = 9; });
    refused("a rule reading an unknown parameter", [](Json& g) { g["nodes"][4]["transitions"][0]["rules"][0]["parameter"] = "Velocity"; });
    refused("an unknown comparison", [](Json& g) { g["nodes"][4]["transitions"][0]["rules"][0]["compare"] = "Bigger"; });
    refused("states on a node type without states", [](Json& g) { g["nodes"][2]["states"] = Json::array(); });
    refused("a node id given as text", [](Json& g) { g["links"][0]["from"]["node"] = "two"; });
    refused("another domain", [](Json& g) { g["domain"] = "AudioGraph"; });

    const Json types = NodeTypesJson(domain);
    CHECK(types.size() == 5 && types[0]["category"] == "Blending" && types[1]["type"] == "Mix" && types[1].contains("variableInputs") &&
          types[3]["type"] == "Clip" && types[3]["properties"]["Clip"] == "0", "the domain's node types: sorted by category, pins, defaults");
}
#endif
