import asyncio
from contextlib import asynccontextmanager
import os


@asynccontextmanager
async def stdio_client(server):
    proc = await asyncio.create_subprocess_exec(server.command, *server.args, env=dict(os.environ, **(server.env or {})),
                                                stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, limit=1 << 27)
    try:
        yield proc.stdout, proc.stdin
    finally:
        proc.stdin.close()
        await asyncio.wait_for(proc.wait(), 20)
