"""Exercise editor diagnostics over the language server's stdio protocol."""

import io
import json
import os
from pathlib import Path
from queue import Queue
import subprocess
import sys
from tempfile import TemporaryDirectory
from threading import Thread


def frame(message):
    body = json.dumps({"jsonrpc": "2.0", **message}).encode()
    return f"Content-Length: {len(body)}\r\n\r\n".encode() + body


def read_messages(stream):
    while header := stream.readline():
        name, size = header.decode().split(":", 1)
        if name.lower() != "content-length" or stream.readline() != b"\r\n":
            raise AssertionError(f"invalid LSP frame: {header!r}")
        yield json.loads(stream.read(int(size)))


def messages(output):
    return read_messages(io.BytesIO(output))


class Session:
    def __init__(self, refresh=False):
        self.process = subprocess.Popen(
            [str(Path(sys.argv[1]).resolve())],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        )
        self.inbox = Queue()
        self.refresh = refresh

    def __enter__(self):
        Thread(target=self.read, daemon=True).start()
        self.send({
            "id": 1,
            "method": "initialize",
            "params": {"capabilities": {"workspace": {"inlayHint": {"refreshSupport": self.refresh}}}},
        })
        assert self.receive()["result"]["capabilities"]["inlayHintProvider"] is True
        return self

    def __exit__(self, exc_type, exc, traceback):
        try:
            if exc_type is None:
                self.send({"id": 2, "method": "shutdown"}, {"method": "exit"})
                assert self.receive()["id"] == 2
                assert self.process.wait(timeout=10) == 0
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait()
            self.process.stdin.close()
            self.process.stdout.close()

    def read(self):
        try:
            for message in read_messages(self.process.stdout):
                self.inbox.put(message)
        except Exception as error:
            self.inbox.put(error)
        finally:
            self.inbox.put(EOFError("lisls closed its output"))

    def send(self, *requests):
        self.process.stdin.write(b"".join(map(frame, requests)))
        self.process.stdin.flush()

    def receive(self):
        message = self.inbox.get(timeout=20)
        if isinstance(message, Exception):
            raise message
        return message

    def diagnostic(self, uri):
        message = self.receive()
        assert message.get("method") == "textDocument/publishDiagnostics", message
        assert message["params"]["uri"] == uri, message
        return message["params"]

    def request(self, request):
        self.send(request)
        reply = self.receive()
        assert reply.get("id") == request["id"], reply
        return reply


def open_doc(uri, text, version=1):
    return {
        "method": "textDocument/didOpen",
        "params": {"textDocument": {"uri": uri, "version": version, "text": text}},
    }


def change_doc(uri, text, version):
    return {
        "method": "textDocument/didChange",
        "params": {
            "textDocument": {"uri": uri, "version": version},
            "contentChanges": [{"text": text}],
        },
    }


def close_doc(uri):
    return {"method": "textDocument/didClose", "params": {"textDocument": {"uri": uri}}}


def query(id_, method, uri, line, character):
    return {
        "id": id_,
        "method": f"textDocument/{method}",
        "params": {
            "textDocument": {"uri": uri},
            "position": {"line": line, "character": character},
        },
    }


def run_server(requests):
    result = subprocess.run(
        [str(Path(sys.argv[1]).resolve())],
        input=b"".join(message if isinstance(message, bytes) else frame(message) for message in [
            {"id": 1, "method": "initialize", "params": {}},
            *requests,
            {"id": 2, "method": "shutdown"},
            {"method": "exit"},
        ]),
        capture_output=True,
        timeout=30,
    )
    if result.returncode:
        raise AssertionError(f"lisls returned {result.returncode}: {result.stderr.decode(errors='replace')}")
    return list(messages(result.stdout))


def diagnostics_test():
    uri = (Path.cwd() / "editor diagnostics.lis").as_uri()
    source = "fn main() -> i32 { let x: i32; /* 中文 😀 */ ret x; }"
    updates = [
        open_doc(uri, source),
        change_doc(uri, "fn main() -> i32 { let x = ; ret 0; }", 2),
        change_doc(uri, "fn main() -> i32 { ret 0; }", 3),
        change_doc(uri, "fn bad() -> &i32 { let x = 0; ret &x; }", 4),
    ]
    notifications = []
    with Session() as session:
        for update in updates:
            session.send(update)
            notifications.append(session.diagnostic(uri))
    codes = [
        [diag.get("code", "") for diag in params["diagnostics"] if diag["severity"] == 1]
        for params in notifications
    ]
    assert len(codes) == 4, codes
    assert codes[0] == ["E3011"], codes
    assert any(code.startswith("E2") for code in codes[1]), codes
    assert codes[2] == [], codes
    assert codes[3] == ["E4007"], codes
    assert [notice["version"] for notice in notifications] == [1, 2, 3, 4]
    use_column = len(source[:source.rindex("x")].encode("utf-16-le")) // 2
    diagnostic = next(d for d in notifications[0]["diagnostics"] if d.get("code") == "E3011")
    assert diagnostic["range"]["start"] == {"line": 0, "character": use_column}, diagnostic


def completion_test():
    with TemporaryDirectory(prefix="lis editor ") as directory:
        root = Path(directory).resolve()
        (root / "helper.lis").write_text("fn imported() -> i32 { ret 7; }", encoding="utf-8")
        uri = (root / "a file.lis").as_uri()
        if os.name == "nt":
            uri = uri[:9] + uri[9:].replace(":/", "%3A/", 1)
        other = (root / "other.lis").as_uri()
        text = "\n".join([
            "impt helper { imported };",
            "struct Box { pub value: i32, hidden: i32 }",
            "impl Box { fn new() -> Box { ret Box { value: 1, hidden: 2 }; } fn read(self: &Box) -> i32 { ret self.value; } }",
            "fn separate() -> i32 { let sibling = 0; ret sibling; }",
            "fn main() -> i32 {",
            "    let box = Box::new();",
            "    { let inner = 1; }",
            "    ret imported();",
            "}",
        ])
        broken = text.replace("    ret imported();", "    box.")
        with Session() as session:
            session.send(open_doc(uri, text), open_doc(other, "fn main() -> i32 { let stranger = 9; ret stranger; }"))
            notice = session.diagnostic(uri)
            assert [d for d in notice["diagnostics"] if d["severity"] == 1] == [], notice
            session.diagnostic(other)
            responses = {request["id"]: session.request(request) for request in [
                query(11, "completion", uri, 7, 4),
                query(12, "hover", uri, 7, 10),
                query(13, "definition", uri, 7, 10),
            ]}
            session.send(change_doc(uri, broken, 2))
            session.diagnostic(uri)
            responses.update({request["id"]: session.request(request) for request in [
                query(14, "completion", uri, 7, 8),
                query(15, "completion", uri, -1, 0),
                {"id": 16, "method": "lis/testUnknown"},
            ]})
            session.send(close_doc(uri))
            assert session.diagnostic(uri) == {"uri": uri, "diagnostics": []}
        labels = {item["label"] for item in responses[11]["result"]}
        assert {"box", "imported"} <= labels, labels
        assert not labels.intersection({"sibling", "inner", "stranger"}), labels
        assert responses[12]["result"]["contents"]["value"] == "```lis\nfn() -> int32\n```", responses[12]
        assert responses[13]["result"][0]["uri"].endswith("/helper.lis"), responses[13]
        members = {item["label"]: item for item in responses[14]["result"]}
        assert set(members) == {"value", "read"}, members
        assert "int32" in members["read"]["detail"], members
        assert responses[15]["error"]["code"] == -32602, responses[15]
        assert responses[16]["error"]["code"] == -32601, responses[16]


def inlay_request(uri, start_line=0, start_col=0, end_line=9, end_col=0):
    return {
        "id": 17,
        "method": "textDocument/inlayHint",
        "params": {
            "textDocument": {"uri": uri},
            "range": {
                "start": {"line": start_line, "character": start_col},
                "end": {"line": end_line, "character": end_col},
            },
        },
    }


def inlay_test():
    uri = (Path.cwd() / "inferred types.lis").as_uri()
    source = "\n".join([
        "impt option { Option };",
        "let globalValue = 1;",
        "fn main() -> i32 {",
        "    let explicit: i32 = 9;",
        "    /* 中文 😀 */ let mut value = explicit;",
        "    let borrowed = &value;",
        "    let wrapped = Option<i32>::Some(3);",
        '    let message = "Lis";',
        "    ret *borrowed;",
        "}",
    ])
    with Session(refresh=True) as session:
        def wait_for_analysis(version):
            notice = session.diagnostic(uri)
            assert notice["version"] == version, notice
            refresh = session.receive()
            assert refresh["method"] == "workspace/inlayHint/refresh", refresh
            session.send({"id": refresh["id"], "result": None})
            return notice["diagnostics"]

        session.send(open_doc(uri, source))
        assert wait_for_analysis(1) == []
        expected = {
            1: ("globalValue", ": i32"),
            4: ("value", ": i32"),
            5: ("borrowed", ": &i32"),
            6: ("wrapped", ": Option<i32>"),
            7: ("message", ": CStr"),
        }
        hints = session.request(inlay_request(uri))["result"]
        assert len(hints) == len(expected), hints
        for hint in hints:
            line = hint["position"]["line"]
            name, label = expected.pop(line)
            line_text = source.splitlines()[line]
            end = line_text.index(name) + len(name)
            assert hint["position"]["character"] == len(line_text[:end].encode("utf-16-le")) // 2, hint
            assert hint["label"] == label and hint["kind"] == 1 and "textEdits" not in hint, hint

        assert session.request(inlay_request(uri, start_line=5, end_line=6))["result"] == [hints[2]]
        assert session.request(inlay_request(uri, start_line=5, end_line=4))["error"]["code"] == -32602
        hover = session.request(query(18, "hover", uri, 4, hints[1]["position"]["character"] - 2))
        assert hover["result"]["contents"]["value"] == "```lis\nint32\n```", hover

        session.send(change_doc(uri, source.replace("let mut value =", "let mut value: i32 ="), 2))
        assert wait_for_analysis(2) == []
        updated = session.request(inlay_request(uri))["result"]
        assert updated == [hint for hint in hints if hint["position"]["line"] != 4], updated
        session.send(change_doc(uri, source.replace("= explicit;", "= ;"), 3))
        assert any(d["severity"] == 1 for d in wait_for_analysis(3))
        assert session.request(inlay_request(uri))["result"] == []
        session.send(close_doc(uri))
        assert session.diagnostic(uri) == {"uri": uri, "diagnostics": []}
        assert session.request(inlay_request(uri))["result"] == []


def background_test():
    stress_path = Path(__file__).resolve().parents[1] / "Benchmarks" / "stress.lis"
    stress = stress_path.read_text(encoding="utf-8")
    uri = stress_path.as_uri()
    other = (Path.cwd() / "other.lis").as_uri()
    small = "fn main() -> i32 { let ready = 1; ret ready; }"
    with Session() as session:
        session.send(open_doc(other, small))
        assert session.diagnostic(other)["diagnostics"] == []
        session.send(open_doc(uri, stress), query(20, "hover", other, 0, small.rindex("ready")))
        reply = session.receive()
        assert reply.get("id") == 20, reply  # The stress analysis cannot block another document's hover.
        assert reply["result"]["contents"]["value"] == "```lis\nint32\n```", reply
        session.send(change_doc(uri, stress, 2), change_doc(uri, small, 3))
        assert session.diagnostic(uri) == {"uri": uri, "version": 3, "diagnostics": []}
        session.send(change_doc(uri, stress, 4), close_doc(uri), open_doc(uri, small))
        assert session.diagnostic(uri) == {"uri": uri, "diagnostics": []}
        assert session.diagnostic(uri) == {"uri": uri, "version": 1, "diagnostics": []}


def framing_test():
    replies = run_server([b"Content-Length: 1\r\n\r\n{"])
    assert replies[1]["error"]["code"] == -32700, replies
    assert replies[2]["id"] == 2, replies  # The malformed JSON did not end the session.
    result = subprocess.run(
        [str(Path(sys.argv[1]).resolve())],
        input=b"Content-Length: invalid\r\n\r\n",
        capture_output=True,
        timeout=10,
    )
    assert result.returncode == 1, result
    assert next(messages(result.stdout))["error"]["code"] == -32700, result


if __name__ == "__main__":
    diagnostics_test()
    completion_test()
    inlay_test()
    background_test()
    framing_test()
    print("Editor protocol, diagnostics, completion, hover and inlay hints passed.")
