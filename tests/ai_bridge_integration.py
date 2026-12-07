"""Exercise HTTP on a real loopback socket and MCP over the production stdio script."""
import base64
import http.client
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time


def check_workflow(endpoint, script):
    details = json.loads(endpoint.read_text(encoding="utf-8"))
    assert details["url"] == f"http://127.0.0.1:{details['port']}"
    assert details["docTitle"] == "Rig API test"
    auth = {"Authorization": f"Bearer {details['token']}"}

    def request(route, data=None, *, headers=auth, status=200):
        client = http.client.HTTPConnection("127.0.0.1", details["port"], timeout=12)
        try:
            if data is None:
                client.request("GET", route, headers=headers)
            else:
                fields = {"Content-Type": "application/json", **headers}
                payload = data if isinstance(data, bytes) else json.dumps(data).encode()
                client.request("POST", route, body=payload, headers=fields)
            response = client.getresponse()
            payload = response.read()
            assert response.status == status, (route, response.status, payload[:400])
            if response.getheader("Content-Type") == "image/png":
                return payload
            return json.loads(payload)
        finally:
            client.close()

    request("/v1/state", headers={}, status=401)
    request("/v1/state", headers={**auth, "Host": "example.invalid"}, status=403)
    request("/v1/state", headers={**auth, "Origin": "https://example.invalid"}, status=403)
    request("/v1/history/undo", b"{" + b" " * 131072, status=413)
    request("/v1/history/undo", b'{"x":' + b"[" * 30 + b"0" + b"]" * 30 + b"}", status=400)
    state = request("/v1/state")
    assert state["canvas"] == {"width": 96, "height": 72, "fps": 24}
    assert len(state["layers"]) == 2 and not state["bones"]

    # The first command mutates a draft. A subsequent rejected command rolls it back.
    request("/v1/bones/batch", {"operations": [
        {"op": "create", "name": "Rolled back"},
        {"op": "create", "name": "Missing parent", "parent": 333},
    ]}, status=422)
    unchanged = request("/v1/state")
    assert not unchanged["bones"] and unchanged["generation"] == state["generation"]
    created = request("/v1/bones/batch", {"operations": [
        {"op": "create", "name": "Root", "ref": "root", "translation": [10, 18], "length": 18},
        {"op": "create", "name": "Tip", "ref": "tip", "parent": "root", "translation": [18, 0], "length": 18},
    ]})
    root, tip = created["createdIds"]
    assert created["references"] == {"root": root, "tip": tip}
    assert request("/v1/history/undo", {})["changed"]
    assert not request("/v1/state")["bones"]
    assert request("/v1/history/redo", {})["changed"]
    assert request("/v1/state")["bones"][1]["worldOrigin"] == [28, 18]

    mesh = request("/v1/rig/auto_mesh_weight", {"layerId": 1, "boneIds": [root, tip]})["meshIndex"]
    bound = request("/v1/state")["meshes"][mesh]
    assert bound["weightedVertices"] == bound["vertices"] > 0
    assert bound["boundBoneIds"] == [root, tip]
    assert request("/v1/history/undo", {})["changed"]
    assert len(request("/v1/state")["meshes"]) == 1
    assert request("/v1/history/redo", {})["changed"]
    assert request("/v1/ik", {"boneIds": [root, tip], "target": [35, 20]})["id"] > 0
    assert request("/v1/sway", {"boneIds": [root, tip], "preset": 0, "motion": "angular"})["id"] > 0
    assert request("/v1/physics", {"boneIds": [root, tip], "preset": 0})["changed"]
    pin = request("/v1/state")["meshes"][0]["pins"][0]["id"]
    assert request("/v1/sway", {"meshIndex": 0, "pinId": pin, "preset": 0, "amplitudePx": 2})["changed"]
    assert request("/v1/state")["meshes"][0]["pins"][1]["swayEnabled"]
    assert request("/v1/physics", {"meshIndex": 0, "pinId": pin, "preset": 0})["changed"]

    keys = {"newClip": {"name": "Wave", "duration": 1}, "keys": [
        {"boneId": tip, "channel": "rotation", "time": 0, "value": 0, "interpolation": "linear"},
        {"boneId": tip, "channel": "rotation", "time": 0.5, "value": 0.2, "interpolation": "hold"},
        {"pinId": pin, "meshIndex": 0, "time": 0.5, "target": [35, 32], "interpolation": "bezier"},
    ]}
    assert request("/v1/keyframes/batch", keys)["clip"] == 0
    clip = request("/v1/state")["animations"][0]
    assert clip["boneTracks"][0]["keyTimes"]["rotation"] == [0, 0.5]
    assert clip["pinTracks"][0]["keyTimes"]["x"] == [0.5]
    png = request("/v1/viewport.png?clip=0&time=0.5")
    assert png.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II", png[16:24]) == (96, 72)
    request("/v1/viewport.png?clip=999", status=422)
    assert request("/v1/history/undo", {})["changed"]
    assert not request("/v1/state")["animations"]
    assert request("/v1/history/redo", {})["changed"]
    assert request("/v1/bones/batch", {"operations": [
        {"op": "update", "id": tip, "name": "Renamed", "translation": [20, 0]},
    ]})["changed"]
    assert request("/v1/state")["bones"][1]["name"] == "Renamed"
    assert request("/v1/bones/batch", {"operations": [{"op": "delete", "id": tip}]})["changed"]
    assert len(request("/v1/state")["bones"]) == 1
    assert request("/v1/history/undo", {})["changed"]

    messages = [
        {"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18"}},
        {"method": "notifications/initialized"},
        {"id": 2, "method": "tools/list"},
        {"id": 3, "method": "tools/call", "params": {"name": "rig_state"}},
        {"id": 4, "method": "tools/call", "params": {"name": "rig_viewport", "arguments": {"clip": 0, "time": 0.5}}},
        {"id": 5, "method": "tools/call", "params": {"name": "rig_viewport", "arguments": {"clip": 999}}},
    ]
    raw = "".join(json.dumps({"jsonrpc": "2.0", **message}) + "\n" for message in messages).encode()
    completed = subprocess.run(
        [sys.executable, str(script), "--endpoint-file", str(endpoint)],
        input=raw, capture_output=True, timeout=20, check=True,
    )
    responses = [json.loads(line) for line in completed.stdout.splitlines()]
    assert [r["id"] for r in responses] == [1, 2, 3, 4, 5]
    assert responses[0]["result"]["protocolVersion"] == "2025-06-18"
    assert len(responses[1]["result"]["tools"]) == 10
    content = responses[2]["result"]["content"][0]
    assert json.loads(content["text"])["animations"][0]["name"] == "Wave"
    assert base64.b64decode(responses[3]["result"]["content"][0]["data"]).startswith(b"\x89PNG")
    assert responses[4]["result"]["isError"]


def main():
    host = Path(sys.argv[1])
    script = Path(sys.argv[2])
    with tempfile.TemporaryDirectory(prefix="ae-rig-bridge-") as temp:
        directory = Path(temp)
        endpoint = directory / "editor-endpoint.json"
        stop = directory / "stop"
        with subprocess.Popen([str(host), str(endpoint), str(stop)]) as child:
            try:
                deadline = time.monotonic() + 10
                while not endpoint.is_file():
                    assert child.poll() is None, f"Host exited with {child.returncode}"
                    assert time.monotonic() < deadline, "Test endpoint did not appear"
                    time.sleep(0.04)
                check_workflow(endpoint, script)
            finally:
                stop.touch()
                try:
                    child.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
                    raise
        assert child.returncode == 0, child.returncode
        assert not endpoint.exists(), "The editor endpoint was not removed"
        assert not endpoint.with_suffix(".json.lock").exists(), "The endpoint lock was not removed"
        print("PASS: authenticated HTTP, atomic rig commands, PNG, MCP stdio and endpoint cleanup")


if __name__ == "__main__":
    main()
