#!/usr/bin/env python3
"""A tiny scripted IRC server, only for staging the README screenshot.

    python3 fake_ircd.py [PORT]     (default 16667, listens on 127.0.0.1 only)

It registers any client, and when the client joins a channel it sends a topic,
a user list and a short scripted conversation. Everything else is ignored.
"""

import asyncio
import os
import sys

SERVER = "irc.example"
USERS = ["@sakura", "riku", "hana", "ren", "kaito"]   # nicks chosen for varied nick colours
TOPIC = "日本語で話そう！ Japanese practice, all levels welcome"
SCRIPT = [
    ("sakura", "おはよう！昨日の勉強会はどうだった？"),
    ("riku", "楽しかったよ。でも時間がなくて、ラーメンを食べられなかった"),
    ("hana", "えー、残念！駅の近くに新しい店ができたらしいよ"),
    ("ren", "I still can't read half of these kanji 😅"),
    ("sakura", "ren: hold Shift and hover over them, it helps a lot"),
    ("riku", "来週の土曜日、みんなで行きませんか？"),
    ("kaito", "行きたい！何時に集まる？"),
]


async def handle(reader, writer):
    nick = "you"

    def send(line):
        writer.write((line + "\r\n").encode())

    while True:
        raw = await reader.readline()
        if not raw:
            break
        line = raw.decode(errors="replace").rstrip("\r\n")
        if os.environ.get("FAKE_IRCD_DEBUG"):
            print("<<", line, file=sys.stderr, flush=True)
        cmd, _, rest = line.partition(" ")
        cmd = cmd.upper()
        if cmd == "CAP":
            sub = rest.split()[0].upper() if rest else ""
            if sub == "LS":
                send(f":{SERVER} CAP * LS :")      # no capabilities
            elif sub == "REQ":
                send(f":{SERVER} CAP * NAK :{rest.partition(':')[2]}")
        elif cmd == "NICK":
            nick = rest.lstrip(":")
        elif cmd == "USER":
            send(f":{SERVER} 001 {nick} :Welcome to the demo network, {nick}")
            send(f":{SERVER} 004 {nick} {SERVER} demo-1.0 io ntk")
            send(f":{SERVER} 422 {nick} :MOTD File is missing")
        elif cmd == "PING":
            send(f":{SERVER} PONG {SERVER} {rest}")
        elif cmd == "JOIN":
            chan = rest.split()[0]
            send(f":{nick}!{nick}@localhost JOIN {chan}")
            send(f":{SERVER} 332 {nick} {chan} :{TOPIC}")
            send(f":{SERVER} 353 {nick} = {chan} :{nick} {' '.join(USERS)}")
            send(f":{SERVER} 366 {nick} {chan} :End of /NAMES list.")
            await writer.drain()
            for who, text in SCRIPT:
                await asyncio.sleep(0.15)
                send(f":{who}!{who}@localhost PRIVMSG {chan} :{text}")
                await writer.drain()
        elif cmd == "QUIT":
            break
        await writer.drain()
    writer.close()


async def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 16667
    server = await asyncio.start_server(handle, "127.0.0.1", port)
    async with server:
        await server.serve_forever()


if __name__ == "__main__":
    asyncio.run(main())
