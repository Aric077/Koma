"""The few calls the original tests make on the `mcp` package, for a machine without it. The real package wins when installed."""
import json
from types import SimpleNamespace


def _wrap(value):
    if isinstance(value, dict):
        return SimpleNamespace(**{k: value[k] if k in ("inputSchema", "properties") else _wrap(value[k]) for k in value})
    return [_wrap(v) for v in value] if isinstance(value, list) else value


class StdioServerParameters:
    def __init__(self, command, args=(), env=None):
        self.command, self.args, self.env = command, list(args), env


class ClientSession:
    def __init__(self, read, write):
        self.read, self.write, self.next = read, write, 0

    async def __aenter__(self):
        return self

    async def __aexit__(self, *exc):
        return False

    async def _send(self, **message):
        self.write.write(json.dumps(dict(message, jsonrpc="2.0"), ensure_ascii=False).encode() + b"\n")
        await self.write.drain()

    async def _call(self, method, **params):
        self.next += 1
        await self._send(id=self.next, method=method, params=params)
        answer = json.loads(await self.read.readline())
        assert answer["jsonrpc"] == "2.0" and answer["id"] == self.next, answer
        if "error" in answer:
            raise RuntimeError(answer["error"])
        return _wrap(answer["result"])

    async def initialize(self):
        result = await self._call("initialize", protocolVersion="2025-06-18", capabilities={},
                                  clientInfo={"name": "koma-tests", "version": "1"})
        await self._send(method="notifications/initialized")
        return result

    async def send_ping(self):
        return await self._call("ping")

    async def list_tools(self):
        return await self._call("tools/list")

    async def call_tool(self, name, arguments):
        result = await self._call("tools/call", name=name, arguments=arguments)
        result.isError = getattr(result, "isError", False)
        return result
