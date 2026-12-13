"""Internet checks for a client in an isolated Linux network namespace."""
import ipaddress
import os
import socket
import ssl
import struct
import sys

HOST = "example.com"
DEVICE = "fwpoint0"


def route_default():
    # RTM_NEWROUTE, main table, link scope. Never replace an existing route.
    index = socket.if_nametoindex(DEVICE)
    route = struct.pack("=8BI", socket.AF_INET, 0, 0, 0, 254, 4, 253, 1, 0)
    route += struct.pack("=HHI", 8, 4, index)  # RTA_OIF
    header = struct.pack("=IHHII", len(route) + 16, 24, 0x605, 1, 0)
    with socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, socket.NETLINK_ROUTE) as nl:
        nl.settimeout(2)
        nl.sendto(header + route, (0, 0))
        data = nl.recv(8192)
        if len(data) < 20 or struct.unpack_from("=H", data, 4)[0] != 2:
            raise ConnectionError("missing route acknowledgement")
        error = -struct.unpack_from("=i", data, 16)[0]
        if error:
            raise OSError(error, os.strerror(error))


def web_socket():
    # This helper has one fixed HTTPS target. No destination comes from IPC.
    socket.if_nametoindex(DEVICE)
    addresses = socket.getaddrinfo(HOST, 443, socket.AF_INET, socket.SOCK_STREAM)
    for _, _, _, _, addr in addresses:
        if not ipaddress.ip_address(addr[0]).is_global:
            continue
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            sock.settimeout(5)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, DEVICE.encode() + b"\0")
            sock.connect(addr)
            return sock
        except OSError as error:
            print(addr, error, file=sys.stderr)
            sock.close()
    raise ConnectionError("no HTTPS path")


def verify_internet():
    ctx = ssl.create_default_context(cafile="/etc/ssl/certs/ca-certificates.crt")
    with web_socket() as sock, ctx.wrap_socket(sock, server_hostname=HOST) as tls:
        tls.sendall(b"HEAD / HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n\r\n")
        with tls.makefile("rb") as response:
            if not response.readline(512).startswith(b"HTTP/1.1 200 "):
                raise ConnectionError("unexpected HTTPS response")


if __name__ == "__main__":
    if os.getenv("FORTIS_DISPOSABLE_LAB") != "yes":
        sys.exit("isolated client required")
    if sys.argv[1:] == ["web"]:
        from relay import pump
        with web_socket() as stream:
            pump(stream, 0, 1)
    else:
        verify_internet()
