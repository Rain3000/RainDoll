"""Bridge an MCP stdio client to the currently open Rig editor."""

import argparse
import base64
import http.client
import json
import os
from pathlib import Path
import re
import sys
from urllib.parse import urlencode


PROTOCOLS = ("2025-11-25", "2025-06-18", "2025-03-26")
MAX_MESSAGE = 256 * 1024
MAX_RESPONSE = 16 * 1024 * 1024


def obj(properties=None, required=()):
    return {
        "type": "object",
        "properties": properties or {},
        "required": list(required),
        "additionalProperties": False,
    }


def array(items, minimum=1, maximum=256):
    return {"type": "array", "items": items, "minItems": minimum, "maxItems": maximum}


ID = {"type": "integer", "minimum": 1, "maximum": 4294967295}
INDEX = dict(ID, minimum=0)
NUMBER = {"type": "number"}
SECONDS = {"type": "number", "minimum": 0, "maximum": 3600}
BOOLEAN = {"type": "boolean"}
NAME = {"type": "string", "minLength": 1, "maxLength": 128}
PAIR = array(NUMBER, 2, 2)
BONE_REF = {"anyOf": [ID, NAME]}
PARENT = {"anyOf": [INDEX, NAME], "description": "Use 0 for a root, or use an earlier bone's ref."}
BONE_TRANSFORM = {
    "translation": dict(PAIR, description="Parent-local pixels. Root coordinates are canvas pixels."),
    "rotation": dict(NUMBER, description="Clockwise angle in radians."),
    "scale": PAIR,
    "shear": PAIR,
}
BONE_OP = {
    "oneOf": [
        obj({"op": {"const": "create"}, "name": NAME, "ref": NAME, "parent": PARENT,
             "length": NUMBER, **BONE_TRANSFORM}, ("op", "name")),
        obj({"op": {"const": "update"}, "id": BONE_REF, "name": NAME, "parent": PARENT,
             "length": NUMBER, **BONE_TRANSFORM}, ("op", "id")),
        obj({"op": {"const": "delete"}, "id": BONE_REF}, ("op", "id")),
    ]
}
INTERPOLATION = {"type": "string", "enum": ["hold", "linear", "bezier"]}
BONE_KEY = obj({
    "boneId": ID, "time": SECONDS, "value": NUMBER, "interpolation": INTERPOLATION,
    "channel": {"type": "string", "enum": ["x", "y", "rotation", "scaleX", "scaleY", "shearX", "shearY"]},
}, ("boneId", "time", "channel", "value"))
PIN_KEY = obj({
    "pinId": ID, "meshIndex": INDEX, "time": SECONDS, "target": PAIR,
    "rotation": NUMBER, "scale": NUMBER, "interpolation": INTERPOLATION,
}, ("pinId", "meshIndex", "time", "target"))
PHYSICS_FIELDS = {field: NUMBER for field in
                  ("inertia", "strength", "damping", "mass", "wind", "gravity", "speedLimit", "mix")}
PHYSICS_FIELDS["enabled"] = BOOLEAN
SWAY_FIELDS = {"enabled": BOOLEAN, "frequencyHz": NUMBER, "noiseStrength": NUMBER, "alignToClipLoop": BOOLEAN}


def tool(path, description, schema, method="POST", destructive=False):
    return path, method, {
        "description": description,
        "inputSchema": schema,
        "annotations": {"readOnlyHint": method == "GET", "destructiveHint": destructive, "openWorldHint": False},
    }


TOOLS = {
    "rig_state": tool(
        "/v1/state", "Read canvas, layer bounds, bone IDs and bind coordinates, meshes, pins, animations, and constraints.",
        obj(), "GET",
    ),
    "rig_viewport": tool(
        "/v1/viewport.png", "Return a PNG of the Rig canvas. Pass time in seconds or a zero-based clip index to sample animation.",
        obj({"time": SECONDS, "clip": INDEX}), "GET",
    ),
    "rig_edit_bones": tool(
        "/v1/bones/batch", "Create, update or delete bones in order as one undo step. Requires Setup mode. "
        "Use ref on a create operation to refer to that bone later in the same batch.",
        obj({"operations": array(BONE_OP)}, ("operations",)), destructive=True,
    ),
    "rig_auto_mesh_weight": tool(
        "/v1/rig/auto_mesh_weight", "Generate a mesh if absent and assign smooth bone weights. Requires Setup mode.",
        obj({"layerId": ID, "boneIds": array(ID), "interiorSpacing": NUMBER, "falloffPower": NUMBER,
             "smoothRadius": NUMBER}, ("layerId", "boneIds")), destructive=True,
    ),
    "rig_ik": tool(
        "/v1/ik", "Create IK for one or two connected bones, or update an existing constraint by ID. Requires Setup mode.",
        obj({"id": ID, "name": NAME, "boneIds": array(ID, 1, 2), "target": PAIR,
             "mix": NUMBER, "enabled": BOOLEAN, "bendPositive": BOOLEAN}),
    ),
    "rig_sway": tool(
        "/v1/sway", "Configure AutoSway for a continuous bone chain, existing constraint ID, or a position/bend pin. "
        "Use preset from swayPresets or pinSwayPresets in rig_state. For pins use meshIndex and pinId. "
        "A pin preset applies to the pin chain. Requires Setup mode.",
        obj({
            **SWAY_FIELDS, "id": ID, "name": NAME, "boneIds": array(ID), "meshIndex": INDEX, "pinId": ID, "preset": INDEX,
            "motion": {"type": "string", "enum": ["angular", "orbit"]}, "amplitudeRadians": NUMBER,
            "amplitudePx": NUMBER, "angleRadians": NUMBER, "phaseRadians": NUMBER, "distanceRatio": NUMBER,
            "roundness": NUMBER, "phaseLagRadians": NUMBER, "delaySecondsPerBone": NUMBER,
            "fixRoot": BOOLEAN, "fixTip": BOOLEAN, "mix": NUMBER,
        }),
    ),
    "rig_physics": tool(
        "/v1/physics", "Configure one bone or pin, or apply a preset from rig_state to a bone chain or pin. "
        "Use boneId, boneIds with preset, or meshIndex with pinId. Requires Setup mode.",
        obj({
            **PHYSICS_FIELDS, "boneId": ID, "boneIds": array(ID), "meshIndex": INDEX, "pinId": ID,
            "preset": INDEX, "angleLimitRadians": NUMBER, "translateX": BOOLEAN, "translateY": BOOLEAN,
            "rotate": BOOLEAN, "scaleX": BOOLEAN, "shearX": BOOLEAN,
        }),
    ),
    "rig_keyframes": tool(
        "/v1/keyframes/batch", "Key bone channels or pin transforms in one undo step. Use an existing zero-based clip, "
        "omit clip for the active clip, or supply newClip. Time is in seconds and rotation is in radians.",
        obj({"clip": INDEX, "newClip": obj({"name": NAME, "duration": SECONDS}, ("name",)),
             "keys": array({"oneOf": [BONE_KEY, PIN_KEY]})}, ("keys",)),
    ),
    "rig_undo": tool("/v1/history/undo", "Undo the most recent Rig document command.", obj(), destructive=True),
    "rig_redo": tool("/v1/history/redo", "Redo the most recent undone Rig document command.", obj(), destructive=True),
}


def call_editor(endpoint_path, path, method, arguments):
    try:
        with endpoint_path.open(encoding="utf-8") as stream:
            endpoint = json.load(stream)
    except FileNotFoundError as error:
        raise ValueError("Open the Rig editor in After Effects or RigStandalone first.") from error
    if not isinstance(endpoint, dict):
        raise ValueError("Invalid local Rig endpoint descriptor.")
    port = endpoint.get("port")
    token = endpoint.get("token")
    if (type(port) is not int or not 1 <= port <= 65535 or
            not isinstance(token, str) or re.fullmatch(r"[0-9a-f]{64}", token) is None or
            endpoint.get("url") != f"http://127.0.0.1:{port}"):
        raise ValueError("Invalid local Rig endpoint descriptor.")

    headers = {"Authorization": f"Bearer {token}"}
    body = None
    if method == "POST":
        headers["Content-Type"] = "application/json"
        body = json.dumps(arguments, ensure_ascii=False, allow_nan=False).encode("utf-8")
    elif arguments:
        allowed = {"clip", "time"} if path == "/v1/viewport.png" else set()
        if not arguments.keys() <= allowed:
            raise ValueError("Unexpected tool argument.")
        path += "?" + urlencode(arguments)
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=30)
    try:
        connection.request(method, path, body=body, headers=headers)
        response = connection.getresponse()
        payload = response.read(MAX_RESPONSE + 1)
        if len(payload) > MAX_RESPONSE:
            raise ValueError("Rig response exceeds the 16 MiB tool limit.")
        if response.status >= 400:
            error = json.loads(payload).get("error", response.reason)
            raise ValueError(f"Rig HTTP {response.status}: {error}")
        return response.getheader("Content-Type"), payload
    finally:
        connection.close()


class RpcError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


def dispatch(method, params, endpoint_path):
    if not isinstance(params, dict):
        raise RpcError(-32602, "Expected named parameters")
    if method == "initialize":
        requested = params.get("protocolVersion")
        return {
            "protocolVersion": requested if requested in PROTOCOLS else PROTOCOLS[0],
            "capabilities": {"tools": {}},
            "serverInfo": {"name": "ae-rig", "version": "1.0.0"},
            "instructions": "Rig uses top-left canvas coordinates, +X right and +Y down. Bone transforms "
                            "are parent-local. Angles are clockwise radians and time is in seconds. "
                            "Read rig_state for IDs. Apply changes from the Rig window when ready.",
        }
    if method == "ping":
        return {}
    if method == "tools/list":
        return {"tools": [dict(info, name=name) for name, (_, _, info) in TOOLS.items()]}
    if method != "tools/call":
        raise RpcError(-32601, "Method not found")
    name = params.get("name")
    arguments = params.get("arguments", {})
    if not isinstance(name, str) or name not in TOOLS or not isinstance(arguments, dict):
        raise RpcError(-32602, "Unknown tool or invalid arguments")
    path, verb, _ = TOOLS[name]
    try:
        mime_type, payload = call_editor(endpoint_path, path, verb, arguments)
        if mime_type == "image/png":
            content = {"type": "image", "mimeType": mime_type, "data": base64.b64encode(payload).decode("ascii")}
        else:
            content = {"type": "text", "text": payload.decode("utf-8")}
        return {"content": [content], "isError": False}
    except (OSError, ValueError, http.client.HTTPException) as error:
        return {"content": [{"type": "text", "text": str(error)}], "isError": True}


def exchange(raw, endpoint_path):
    response = {"jsonrpc": "2.0", "id": None}
    try:
        try:
            request = json.loads(raw.decode("utf-8"))
        except (ValueError, RecursionError) as error:
            raise RpcError(-32700, "Invalid JSON") from error
        if not isinstance(request, dict) or request.get("jsonrpc") != "2.0":
            raise RpcError(-32600, "Invalid JSON-RPC request")
        method = request.get("method")
        if not isinstance(method, str):
            raise RpcError(-32600, "Expected a method name")
        if "id" not in request:
            return None
        if type(request["id"]) not in (int, str):
            raise RpcError(-32600, "Expected a string or integer request ID")
        response["id"] = request["id"]
        response["result"] = dispatch(method, request.get("params", {}), endpoint_path)
    except RpcError as error:
        response["error"] = {"code": error.code, "message": str(error)}
    except (ValueError, RecursionError):
        response["error"] = {"code": -32602, "message": "Invalid parameters"}
    return response


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--endpoint-file", type=Path, help="Override the local editor descriptor path.")
    args = parser.parse_args()
    endpoint = args.endpoint_file
    if endpoint is None:
        local = os.environ.get("LOCALAPPDATA")
        if not local:
            parser.error("LOCALAPPDATA is unavailable; set --endpoint-file")
        endpoint = Path(local) / "AeRig" / "editor-endpoint.json"
    for raw in iter(lambda: sys.stdin.buffer.readline(MAX_MESSAGE + 1), b""):
        if len(raw) > MAX_MESSAGE:
            while not raw.endswith(b"\n"):
                raw = sys.stdin.buffer.readline(MAX_MESSAGE + 1)
                if not raw:
                    break
            raw = b"invalid JSON"
        response = exchange(raw, endpoint)
        if response is not None:
            data = json.dumps(response, ensure_ascii=True, separators=(",", ":")).encode("utf-8")
            sys.stdout.buffer.write(data + b"\n")
            sys.stdout.buffer.flush()


if __name__ == "__main__":
    main()
