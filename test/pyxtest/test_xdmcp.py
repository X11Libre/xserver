# SPDX-License-Identifier: MIT
#
# Tests for XDMCP, the protocol between the X server and a display manager.
#
# A fake display manager answers the QUERY packet of the server with a
# WILLING packet and reads the REQUEST packet that follows.

import ctypes
import ctypes.util
import socket
import struct
import subprocess
import sys
import time
from dataclasses import dataclass
from typing import List, Optional

import pytest
from xserver import XServerProcess

XDM_PROTOCOL_VERSION = 1
XDM_QUERY = 2
XDM_WILLING = 5
XDM_REQUEST = 7

FAMILY_INTERNET = 0

IFF_LOOPBACK = 0x8

# systems where struct sockaddr starts with its length
_BSD_SYSTEMS = ("freebsd", "netbsd", "openbsd", "dragonfly", "darwin")


class _Ifaddrs(ctypes.Structure):
    pass


_Ifaddrs._fields_ = [
    ("ifa_next", ctypes.POINTER(_Ifaddrs)),
    ("ifa_name", ctypes.c_char_p),
    ("ifa_flags", ctypes.c_uint),
    ("ifa_addr", ctypes.c_void_p),
    ("ifa_netmask", ctypes.c_void_p),
    ("ifa_dstaddr", ctypes.c_void_p),
    ("ifa_data", ctypes.c_void_p),
]


def host_ipv4_addresses() -> List[str]:
    """The IPv4 addresses that the X server registers for XDMCP.

    These are the addresses of the network interfaces, without the loopback
    interfaces, in the sequence of getifaddrs(). See DefineSelf() in
    os/access.c. Returns an empty list if getifaddrs() is not available.
    """
    try:
        libc = ctypes.CDLL(ctypes.util.find_library("c"), use_errno=True)
        getifaddrs = libc.getifaddrs
        freeifaddrs = libc.freeifaddrs
    except (OSError, AttributeError, TypeError):
        return []
    getifaddrs.argtypes = [ctypes.POINTER(ctypes.POINTER(_Ifaddrs))]
    freeifaddrs.argtypes = [ctypes.POINTER(_Ifaddrs)]
    freeifaddrs.restype = None

    first = ctypes.POINTER(_Ifaddrs)()
    if getifaddrs(ctypes.byref(first)) != 0:
        return []

    addresses = []
    entry = first
    while entry:
        ifa = entry.contents
        entry = ifa.ifa_next
        if not ifa.ifa_addr or ifa.ifa_flags & IFF_LOOPBACK:
            continue
        # struct sockaddr_in: the family, the port, the address. The BSD
        # systems have a length and a family of 8 bits each. Other systems
        # have a family of 16 bits.
        raw = ctypes.string_at(ifa.ifa_addr, 8)
        if sys.platform.startswith(_BSD_SYSTEMS):
            family = raw[1]
        else:
            family = struct.unpack_from("=H", raw)[0]
        if family != socket.AF_INET:
            continue
        address = socket.inet_ntoa(raw[4:8])
        if address in ("127.0.0.1", "0.0.0.0") or address in addresses:
            continue
        addresses.append(address)
    freeifaddrs(first)
    return addresses


def _array8(data: bytes) -> bytes:
    return struct.pack(">H", len(data)) + data


class _PacketReader:
    """Reads the fields of an XDMCP packet. All numbers are big-endian."""

    def __init__(self, data: bytes):
        self.data = data
        self.pos = 0

    def card8(self) -> int:
        value = self.data[self.pos]
        self.pos += 1
        return value

    def card16(self) -> int:
        value = struct.unpack_from(">H", self.data, self.pos)[0]
        self.pos += 2
        return value

    def array8(self) -> bytes:
        length = self.card16()
        value = self.data[self.pos : self.pos + length]
        if len(value) != length:
            raise IndexError("ARRAY8 is longer than the packet")
        self.pos += length
        return value

    def array16(self) -> List[int]:
        return [self.card16() for _ in range(self.card8())]

    def array_of_array8(self) -> List[bytes]:
        return [self.array8() for _ in range(self.card8())]


@dataclass
class XdmcpRequest:
    """The fields of a REQUEST packet that the tests use."""

    display_number: int
    connection_types: List[int]
    connection_addresses: List[bytes]

    @classmethod
    def from_bytes(cls, payload: bytes) -> "XdmcpRequest":
        reader = _PacketReader(payload)
        display_number = reader.card16()
        connection_types = reader.array16()
        connection_addresses = reader.array_of_array8()
        return cls(display_number, connection_types, connection_addresses)

    @property
    def ipv4_addresses(self) -> List[str]:
        """The IPv4 addresses for a connection to the server, in sequence."""
        return [
            socket.inet_ntoa(address)
            for kind, address in zip(
                self.connection_types, self.connection_addresses
            )
            if kind == FAMILY_INTERNET and len(address) == 4
        ]


class _FakeDisplayManager:
    """A display manager that does the first steps of an XDMCP session.

    It listens on a UDP port that the system selects. It answers each QUERY
    packet with a WILLING packet. The server then sends a REQUEST packet,
    which wait_for_request() returns. The session stops there: the manager
    sends no ACCEPT packet.
    """

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("0.0.0.0", 0))
        self.port = self.sock.getsockname()[1]

    def close(self) -> None:
        self.sock.close()

    def wait_for_request(self, timeout: float = 30.0) -> Optional[XdmcpRequest]:
        """Return the REQUEST packet of the server, or None after timeout."""
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return None
            self.sock.settimeout(remaining)
            try:
                data, peer = self.sock.recvfrom(8192)
            except socket.timeout:
                return None
            if len(data) < 6:
                continue
            version, opcode, length = struct.unpack_from(">HHH", data)
            if version != XDM_PROTOCOL_VERSION or length != len(data) - 6:
                continue
            if opcode == XDM_QUERY:
                # no authentication, a host name, a status text
                payload = _array8(b"") + _array8(b"pyxtest") + _array8(b"ready")
                header = struct.pack(
                    ">HHH", XDM_PROTOCOL_VERSION, XDM_WILLING, len(payload)
                )
                self.sock.sendto(header + payload, peer)
            elif opcode == XDM_REQUEST:
                try:
                    return XdmcpRequest.from_bytes(data[6:])
                except (IndexError, struct.error):
                    pytest.fail(f"The REQUEST packet is not complete: {data.hex()}")


def _has_xdmcp(server_path) -> bool:
    """True if the server was built with XDMCP: it then has the option -query."""
    try:
        result = subprocess.run(
            [str(server_path), "-help"],
            capture_output=True,
            text=True,
            timeout=30,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return False
    return "-query" in result.stdout + result.stderr


@pytest.fixture
def display_manager():
    """Start a fake display manager."""
    manager = _FakeDisplayManager()
    yield manager
    manager.close()


@pytest.fixture
def manager_address():
    """The address that the X server uses to send packets to the manager."""
    return "127.0.0.1"


@pytest.fixture
def xserver_args(request, display_manager, manager_address):
    if request.config.getoption("--display") is not None:
        pytest.skip("Needs an X server that this test starts with -query")
    try:
        server_path = XServerProcess(
            server_type="xvfb",
            server_path=request.config.getoption("--server-path"),
        ).server_path
    except FileNotFoundError:
        # the xvfb fixture reports this
        server_path = None
    if server_path is not None and not _has_xdmcp(server_path):
        pytest.skip("The X server was built without XDMCP")

    # The REQUEST packet gives the manager addresses for a TCP connection
    # to the server. The server reads -port when it reads -query, so -port
    # comes first.
    return [
        "-listen",
        "tcp",
        "-port",
        str(display_manager.port),
        "-query",
        manager_address,
    ]


class TestXdmcpRequest:
    """Tests for the connection addresses in the REQUEST packet."""

    def test_request_has_each_address_one_time(self, xvfb, display_manager):
        """
        XdmcpRegisterConnection() emptied the list of connection addresses
        on each call. Each address of the host then replaced the one before
        it, and the REQUEST packet had only the last address. A manager that
        cannot reach that address (a VPN, a virtual network interface)
        cannot start the session.

        Start a server with -query. The REQUEST packet must have each
        address of the host, and each one only one time.

        On a host with only one address, the packet is the same with and
        without the fix: the test then only checks the packet.

        Fixed by keeping the list and ignoring an address that is in it
        already.
        """
        addresses = host_ipv4_addresses()
        if not addresses:
            pytest.skip("The host has no IPv4 address besides the loopback")

        request = display_manager.wait_for_request()
        assert xvfb.is_alive, "Server crashed"
        assert request is not None, "The server sent no REQUEST packet"
        assert request.display_number == xvfb.display_num
        assert len(request.connection_types) == len(request.connection_addresses)

        sent = request.ipv4_addresses
        assert len(sent) == len(set(sent)), (
            f"An address is in the REQUEST packet more than one time: {sent}"
        )
        missing = [address for address in addresses if address not in sent]
        assert not missing, (
            f"The REQUEST packet has {sent}, without the host addresses {missing}"
        )


class TestXdmcpRouteAddress:
    """Tests for the sequence of the connection addresses."""

    @pytest.fixture(
        params=[
            pytest.param(0, id="first-address"),
            pytest.param(-1, id="last-address"),
        ]
    )
    def manager_address(self, request):
        # The manager is on this host: the server reaches the address of
        # an interface through that same address.
        addresses = host_ipv4_addresses()
        if not addresses:
            pytest.skip("The host has no IPv4 address besides the loopback")
        return addresses[request.param]

    def test_route_address_is_first(self, xvfb, display_manager, manager_address):
        """
        xdm connects to the first address of the REQUEST packet. On a host
        with more than one network interface (a VPN, virtual networks,
        containers) the first address was frequently one that the manager
        cannot reach, and the login screen did not come.

        Start a server with -query and one of the addresses of the host as
        the manager. The local address of the route to the manager is then
        that address, and it must be the first one in the REQUEST packet.

        On a host with only one address, the packet is the same with and
        without the fix: the test then only checks the packet.

        Fixed by asking the kernel for the local address of the route to
        the manager and sending that address first.
        """
        request = display_manager.wait_for_request()
        assert xvfb.is_alive, "Server crashed"
        assert request is not None, "The server sent no REQUEST packet"

        sent = request.ipv4_addresses
        assert manager_address in sent, (
            f"The REQUEST packet has {sent}, without {manager_address}"
        )
        assert sent[0] == manager_address, (
            f"The first address of the REQUEST packet is {sent[0]}, "
            f"but the route to the manager uses {manager_address}: {sent}"
        )


class TestXdmcpRouteFallback:
    """Tests the fallback when the manager route uses no registered address."""

    def test_unregistered_route_keeps_address_order(self, xvfb, display_manager):
        """A loopback manager address is not advertised as a connection address."""
        addresses = host_ipv4_addresses()
        if not addresses:
            pytest.skip("The host has no IPv4 address besides the loopback")

        request = display_manager.wait_for_request()
        assert xvfb.is_alive, "Server crashed"
        assert request is not None, "The server sent no REQUEST packet"
        assert request.ipv4_addresses == addresses
