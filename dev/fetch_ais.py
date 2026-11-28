#!/usr/bin/env python3
"""Download AI scripts (and the libraries they depend on) from OpenTTD's content service.

Headless test games need computer opponents that actually build and earn money, otherwise the
corporate layer has nothing to work with. This script fetches a few GPL-licensed AIs into the
build directory, where the game finds them (the binary directory is a search path).

Usage:  python dev/fetch_ais.py [--dest build/ai] [NAME ...]
        (default names: CluelessPlus NoNoCAB)

It speaks the same protocol as the game's own "online content" window: a TCP query for the
content list, then an HTTP request to the mirror for the download locations.
"""

import argparse
import gzip
import pathlib
import socket
import struct
import sys
import urllib.request

CONTENT_SERVER = ("content.openttd.org", 3978)
MIRROR_URL = "https://binaries.openttd.org/bananas"
CONTENT_VERSION = "15.3"  # Version of the script API the AIs must be compatible with.

CONTENT_TYPE_AI = 3
CONTENT_TYPE_AI_LIBRARY = 4
PACKET_CLIENT_INFO_LIST = 0
PACKET_SERVER_INFO = 4

SUBDIRECTORY = {CONTENT_TYPE_AI: "", CONTENT_TYPE_AI_LIBRARY: "library"}
DEFAULT_NAMES = ["CluelessPlus", "NoNoCAB"]  # Maintained and known to run on script API 15.


class Reader:
    """Sequential reader of the little-endian fields of one packet."""

    def __init__(self, data):
        self.data = data
        self.pos = 0

    def uint(self, size):
        value = int.from_bytes(self.data[self.pos:self.pos + size], "little")
        self.pos += size
        return value

    def raw(self, size):
        value = self.data[self.pos:self.pos + size]
        self.pos += size
        return value

    def string(self):
        end = self.data.index(b"\0", self.pos)
        value = self.data[self.pos:end].decode("utf-8", "replace")
        self.pos = end + 1
        return value


def request_list(sock, content_type):
    """Ask the content server for everything of one content type."""
    payload = struct.pack("<BIB", content_type, 0xFFFFFFFF, 1) + b"vanilla\0" + CONTENT_VERSION.encode() + b"\0"
    sock.sendall(struct.pack("<HB", len(payload) + 3, PACKET_CLIENT_INFO_LIST) + payload)


def receive_infos(sock):
    """Collect content descriptions until the server stops sending."""
    infos = {}
    buffer = b""
    sock.settimeout(4)
    while True:
        try:
            chunk = sock.recv(65536)
        except socket.timeout:
            break
        if not chunk:
            break
        buffer += chunk
        while len(buffer) >= 3:
            size, packet_type = struct.unpack_from("<HB", buffer)
            if len(buffer) < size:
                break
            packet, buffer = buffer[3:size], buffer[size:]
            if packet_type != PACKET_SERVER_INFO:
                continue
            reader = Reader(packet)
            info = {"type": reader.uint(1), "id": reader.uint(4), "filesize": reader.uint(4),
                    "name": reader.string(), "version": reader.string(), "url": reader.string()}
            reader.string()  # description
            info["unique_id"] = reader.uint(4)
            info["md5"] = reader.raw(16).hex()
            info["dependencies"] = [reader.uint(4) for _ in range(reader.uint(1))]
            infos[info["id"]] = info
    return infos


def resolve(infos, names):
    """Content ids of the named AIs plus, transitively, their dependencies."""
    by_name = {info["name"].lower(): info for info in infos.values() if info["type"] == CONTENT_TYPE_AI}
    wanted, queue = [], []
    for name in names:
        info = by_name.get(name.lower())
        if info is None:
            sys.exit(f"error: no AI named '{name}' is offered for script API {CONTENT_VERSION}")
        queue.append(info["id"])
    while queue:
        content_id = queue.pop()
        if content_id in wanted or content_id not in infos:
            continue
        wanted.append(content_id)
        queue.extend(infos[content_id]["dependencies"])
    return wanted


def download_locations(content_ids):
    """Ask the mirror where the given content ids can be downloaded: {id: url}."""
    body = "".join(f"{content_id}\n" for content_id in content_ids).encode()
    request = urllib.request.Request(MIRROR_URL, data=body, headers={"User-Agent": "content-fetch"})
    locations = {}
    with urllib.request.urlopen(request, timeout=30) as response:
        for line in response.read().decode().splitlines():
            # Each line: <id>,<type>,<filesize>,<url>
            fields = line.strip().split(",", 3)
            if len(fields) == 4:
                locations[int(fields[0])] = fields[3]
    return locations


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--dest", default="build/ai", help="AI directory of the build (default: build/ai)")
    parser.add_argument("names", nargs="*", default=DEFAULT_NAMES, help="names of the AIs to fetch")
    args = parser.parse_args()

    with socket.create_connection(CONTENT_SERVER, timeout=15) as sock:
        request_list(sock, CONTENT_TYPE_AI)
        request_list(sock, CONTENT_TYPE_AI_LIBRARY)
        infos = receive_infos(sock)
    if not infos:
        sys.exit("error: the content server returned nothing")

    wanted = resolve(infos, args.names)
    locations = download_locations(wanted)

    for content_id in wanted:
        info = infos[content_id]
        url = locations.get(content_id)
        if url is None:
            sys.exit(f"error: the mirror has no download location for {info['name']}")
        directory = pathlib.Path(args.dest) / SUBDIRECTORY[info["type"]]
        directory.mkdir(parents=True, exist_ok=True)
        # The game reads plain tar archives; the mirror serves them gzipped.
        target = directory / f"{info['name']}-{info['version']}.tar".replace("/", "_").replace(" ", "_")
        request = urllib.request.Request(url, headers={"User-Agent": "content-fetch"})
        with urllib.request.urlopen(request, timeout=60) as response:
            target.write_bytes(gzip.decompress(response.read()))
        print(f"fetched {info['name']} {info['version']} -> {target}")


if __name__ == "__main__":
    main()
