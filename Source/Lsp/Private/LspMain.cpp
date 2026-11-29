/**
 * Copyright 2026, LiserverYang. All rights reserved.
 * MIT License.
 *
 * lisls — the Lis language server (LSP over stdin/stdout).
 *
 * Framing: `Content-Length: N\r\n\r\n<json>` in, same out. Supported methods:
 * initialize / initialized / shutdown / exit, textDocument/didOpen/didChange/
 * didClose, textDocument/definition/hover/completion/inlayHint.
 */

#include "LspServer.hpp"

#include "llvm/Support/JSON.h"
#include "llvm/Support/raw_ostream.h"

#include <atomic>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace fs = std::filesystem;

// ── framing helpers ─────────────────────────────────────────────────────────

static bool readExact(std::string &out, size_t n)
{
    out.resize(n);
    size_t got = 0;
    while (got < n)
    {
        size_t r = fread(&out[got], 1, n - got, stdin);
        if (r == 0)
            return false;
        got += r;
    }
    return true;
}

/// Read one LSP message body; -1 on EOF, -2 on malformed header.
static int readMessage(std::string &body)
{
    constexpr int maxBody = 16 * 1024 * 1024;
    constexpr size_t maxHeader = 8192;
    std::string line;
    int contentLength = -1;
    size_t headerSize = 0;
    while (true)
    {
        int ch = fgetc(stdin);
        if (ch == EOF)
            return -1;
        if (++headerSize > maxHeader)
            return -2;
        if (ch == '\n')
        {
            if (line.empty())
                break; // end of headers
            const auto [name, value] = llvm::StringRef(line).split(':');
            if (name.equals_insensitive("Content-Length"))
            {
                const auto length = value.trim();
                if (contentLength != -1 || length.empty())
                    return -2;
                const auto [end, error] = std::from_chars(length.begin(), length.end(), contentLength);
                if (error != std::errc{} || end != length.end() || contentLength <= 0 || contentLength > maxBody)
                    return -2;
            }
            line.clear();
        }
        else if (ch != '\r')
        {
            line += (char)ch;
        }
    }
    if (contentLength <= 0)
        return -2;
    if (!readExact(body, (size_t)contentLength))
        return -1;
    return contentLength;
}

static void writeMessage(const llvm::json::Value &msg)
{
    std::string out;
    llvm::raw_string_ostream os(out);
    os << msg;
    os.flush();
    std::string header = "Content-Length: " + std::to_string(out.size()) + "\r\n\r\n";
    static std::mutex outputMutex;
    std::lock_guard lock(outputMutex);
    fwrite(header.data(), 1, header.size(), stdout);
    fwrite(out.data(), 1, out.size(), stdout);
    fflush(stdout);
}

// ── small JSON accessors ────────────────────────────────────────────────────

static std::string getString(const llvm::json::Object *o, llvm::StringRef key)
{
    if (!o)
        return "";
    if (auto s = o->getString(key))
        return s->str();
    return "";
}

static const llvm::json::Object *getObjectField(const llvm::json::Object *o, llvm::StringRef key)
{
    const llvm::json::Value *v = o ? o->get(key) : nullptr;
    return v ? v->getAsObject() : nullptr;
}

static std::optional<std::pair<size_t, size_t>> getPosition(const llvm::json::Object *position)
{
    if (!position)
        return std::nullopt;
    const auto line = position->getInteger("line").value_or(-1);
    const auto character = position->getInteger("character").value_or(-1);
    if (line < 0 || character < 0)
        return std::nullopt;
    return std::pair(static_cast<size_t>(line), static_cast<size_t>(character));
}

static void writeError(llvm::json::Value id, int code, llvm::StringRef message)
{
    writeMessage(llvm::json::Object{
        {"jsonrpc", "2.0"},
        {"id", std::move(id)},
        {"error", llvm::json::Object{{"code", code}, {"message", message}}},
    });
}

static void publishDiagnostics(llvm::json::Object payload)
{
    writeMessage(llvm::json::Object{
        {"jsonrpc", "2.0"},
        {"method", "textDocument/publishDiagnostics"},
        {"params", std::move(payload)},
    });
}

int main(int argc, const char **argv)
{
    // Binary stdio: the CRT's text mode would translate \n → \r\n and corrupt
    // the Content-Length framing on Windows.
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    // The stdlib sits next to the server (<exe dir>/lstdlib), like lisc.exe.
    fs::path exeDir = argc > 0 ? fs::path(argv[0]).parent_path() : fs::path(".");
    fs::path stdLibDir = exeDir / "lstdlib";
    if (!fs::is_directory(stdLibDir))
    {
        std::cerr << "lisls: cannot find stdlib at " << stdLibDir.string() << "\n";
        return 1;
    }

    std::atomic<bool> refreshHints = false;
    int64_t refreshId = 0;
    LspServer server(stdLibDir.string(), [&](llvm::json::Object diagnostics)
        {
        publishDiagnostics(std::move(diagnostics));
        if (refreshHints.load())
        {
            writeMessage(llvm::json::Object{
                {"jsonrpc", "2.0"},
                {"id", "inlay-refresh-" + std::to_string(++refreshId)},
                {"method", "workspace/inlayHint/refresh"},
            });
        } });

    bool shutdownRequested = false;
    while (true)
    {
        std::string body;
        int len = readMessage(body);
        if (len == -2)
        {
            writeError(nullptr, -32700, "Invalid LSP message header");
            return 1;
        }
        if (len < 0)
            break;

        auto parsed = llvm::json::parse(body);
        if (!parsed)
        {
            llvm::consumeError(parsed.takeError());
            writeError(nullptr, -32700, "Invalid JSON");
            continue;
        }
        const llvm::json::Object *req = parsed->getAsObject();
        if (!req)
            continue;

        std::string method = getString(req, "method");
        if (method.empty())
            continue; // The client may be responding to an inlay refresh.
        llvm::json::Value id = req->get("id") ? *req->get("id") : llvm::json::Value(nullptr);
        bool isNotification = req->get("id") == nullptr;

        llvm::json::Value result = llvm::json::Value(nullptr);

        if (method == "initialize")
        {
            const auto *params = getObjectField(req, "params");
            const auto *clientCapabilities = getObjectField(params, "capabilities");
            const auto *workspace = getObjectField(clientCapabilities, "workspace");
            if (const auto *inlay = getObjectField(workspace, "inlayHint"))
                refreshHints.store(inlay->getBoolean("refreshSupport").value_or(false));
            llvm::json::Object sync{{"openClose", true}, {"change", 1 /* full */}};
            llvm::json::Object capabilities{
                {"textDocumentSync", std::move(sync)},
                {"hoverProvider", true},
                {"definitionProvider", true},
                {"inlayHintProvider", true},
                {"completionProvider", llvm::json::Object{{"triggerCharacters", llvm::json::Array{"."}}}},
            };
            result = llvm::json::Object{
                {"capabilities", std::move(capabilities)},
                {"serverInfo", llvm::json::Object{{"name", "lisls"}, {"version", "0.1.0"}}},
            };
        }
        else if (method == "initialized")
        {
            isNotification = true; // no response
        }
        else if (method == "shutdown")
        {
            shutdownRequested = true;
            server.shutdown();
            result = llvm::json::Value(nullptr);
        }
        else if (method == "exit")
        {
            return shutdownRequested ? 0 : 1;
        }
        else if (method == "textDocument/didOpen" || method == "textDocument/didChange")
        {
            const llvm::json::Object *params = getObjectField(req, "params");
            const llvm::json::Object *td = getObjectField(params, "textDocument");
            std::string uri = getString(td, "uri");
            if (!uri.empty())
            {
                if (method == "textDocument/didOpen")
                    server.openDocument(uri, getString(td, "text"), td->getInteger("version"));
                else
                {
                    const auto *changesValue = params->get("contentChanges");
                    const auto *changes = changesValue ? changesValue->getAsArray() : nullptr;
                    if (!changes || changes->empty() || !changes->back().getAsObject())
                        continue;
                    server.changeDocument(uri, getString(changes->back().getAsObject(), "text"), td->getInteger("version"));
                }
            }
            continue; // notification — no response
        }
        else if (method == "textDocument/didClose")
        {
            const llvm::json::Object *params = getObjectField(req, "params");
            const llvm::json::Object *td = getObjectField(params, "textDocument");
            const std::string uri = getString(td, "uri");
            if (!uri.empty())
            {
                server.closeDocument(uri);
                publishDiagnostics(llvm::json::Object{{"uri", uri}, {"diagnostics", llvm::json::Array{}}});
            }
            continue; // notification
        }
        else if (method == "textDocument/inlayHint")
        {
            const auto *params = getObjectField(req, "params");
            const auto uri = getString(getObjectField(params, "textDocument"), "uri");
            const auto *range = getObjectField(params, "range");
            const auto start = getPosition(getObjectField(range, "start"));
            const auto end = getPosition(getObjectField(range, "end"));
            if (uri.empty() || !start || !end || *end < *start)
            {
                if (!isNotification)
                    writeError(std::move(id), -32602, "Expected a document URI and range");
                continue;
            }
            result = server.inlayHints(uri, *start, *end);
        }
        else if (method == "textDocument/definition" || method == "textDocument/hover" || method == "textDocument/completion")
        {
            const llvm::json::Object *params = getObjectField(req, "params");
            const llvm::json::Object *td = getObjectField(params, "textDocument");
            const auto position = getPosition(getObjectField(params, "position"));
            const auto uri = getString(td, "uri");
            if (uri.empty() || !position)
            {
                if (!isNotification)
                    writeError(std::move(id), -32602, "Expected a document URI and position");
                continue;
            }
            const auto [line, character] = *position;
            if (method == "textDocument/definition")
                result = server.definition(uri, line, character);
            else if (method == "textDocument/hover")
                result = server.hover(uri, line, character);
            else
                result = server.completion(uri, line, character);
        }
        else
        {
            if (!isNotification)
                writeError(std::move(id), -32601, "Unknown method");
            continue;
        }

        if (!isNotification)
        {
            writeMessage(llvm::json::Value(llvm::json::Object{
                {"jsonrpc", "2.0"},
                {"id", id},
                {"result", result},
            }));
        }
    }
    return 0;
}
