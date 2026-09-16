# SPDX-License-Identifier: MIT
#
# SYNC extension protocol request builders.

import struct
from dataclasses import dataclass

# SYNC minor opcodes
SyncInitialize = 0
SyncCreateCounter = 2
SyncSetCounter = 3
SyncChangeCounter = 4
SyncDestroyCounter = 6
SyncAwait = 7
SyncCreateAlarm = 8
SyncQueryAlarm = 10
SyncCreateFence = 14
SyncTriggerFence = 15
SyncResetFence = 16
SyncDestroyFence = 17
SyncAwaitFence = 19

# SYNC alarm value mask bits
SyncCACounter = 1 << 0
SyncCAValueType = 1 << 1
SyncCAValue = 1 << 2
SyncCATestType = 1 << 3
SyncCADelta = 1 << 4
SyncCAEvents = 1 << 5

# Value types
SyncAbsolute = 0
SyncRelative = 1

# Test types
SyncPositiveTransition = 0
SyncNegativeTransition = 1
SyncPositiveComparison = 2
SyncNegativeComparison = 3


@dataclass
class InitializeRequest:
    """SyncInitialize request."""

    opcode: int
    major: int = 3
    minor: int = 1

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHBB xx",
            self.opcode,
            SyncInitialize,
            2,  # 8 bytes = 2 words
            self.major,
            self.minor,
        )


@dataclass
class CreateAlarmRequest:
    """SyncCreateAlarm request.

    value_mask selects which attributes are present in the value list.
    """

    opcode: int
    alarm_id: int
    value_mask: int = 0
    values: bytes = b""

    def to_bytes(self, byte_order: str = "<") -> bytes:
        total = 12 + len(self.values)
        pad_len = (4 - total % 4) % 4
        length = (total + pad_len) // 4

        header = struct.pack(
            f"{byte_order}BBH I I",
            self.opcode,
            SyncCreateAlarm,
            length,
            self.alarm_id,
            self.value_mask,
        )
        return header + self.values + b"\x00" * pad_len


@dataclass
class QueryAlarmRequest:
    """SyncQueryAlarm request."""

    opcode: int
    alarm_id: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I",
            self.opcode,
            SyncQueryAlarm,
            2,
            self.alarm_id,
        )


@dataclass
class CreateCounterRequest:
    """SyncCreateCounter request (16 bytes)."""

    opcode: int
    counter_id: int
    initial_value_hi: int = 0
    initial_value_lo: int = 0

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I iI",
            self.opcode,
            SyncCreateCounter,
            4,  # length = 4 words
            self.counter_id,
            self.initial_value_hi,
            self.initial_value_lo,
        )


@dataclass
class SetCounterRequest:
    """SyncSetCounter request (16 bytes)."""

    opcode: int
    counter_id: int
    value_hi: int = 0
    value_lo: int = 0

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I iI",
            self.opcode,
            SyncSetCounter,
            4,  # length = 4 words
            self.counter_id,
            self.value_hi,
            self.value_lo,
        )


@dataclass
class DestroyCounterRequest:
    """SyncDestroyCounter request (8 bytes)."""

    opcode: int
    counter_id: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I",
            self.opcode,
            SyncDestroyCounter,
            2,  # length = 2 words
            self.counter_id,
        )


@dataclass
class AwaitRequest:
    """SyncAwait request with variable number of wait conditions.

    Each wait condition is 28 bytes:
      counter(4) + value_type(4) + wait_value_hi(4) + wait_value_lo(4) +
      test_type(4) + event_threshold_hi(4) + event_threshold_lo(4)
    """

    opcode: int
    conditions: list[tuple[int, int, int, int, int, int, int]]
    """List of (counter, value_type, wait_hi, wait_lo, test_type, thresh_hi, thresh_lo)"""

    def to_bytes(self, byte_order: str = "<") -> bytes:
        n = len(self.conditions)
        total_bytes = 4 + n * 28
        length = total_bytes // 4

        header = struct.pack(
            f"{byte_order}BBH",
            self.opcode,
            SyncAwait,
            length,
        )

        payload = b""
        for (
            counter,
            vtype,
            wait_hi,
            wait_lo,
            ttype,
            thresh_hi,
            thresh_lo,
        ) in self.conditions:
            payload += struct.pack(
                f"{byte_order}I I iI I iI",
                counter,
                vtype,
                wait_hi,
                wait_lo,
                ttype,
                thresh_hi,
                thresh_lo,
            )

        return header + payload


@dataclass
class CreateFenceRequest:
    """SyncCreateFence request (16 bytes)."""

    opcode: int
    drawable: int
    fence_id: int
    initially_triggered: int = 0

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I I B xxx",
            self.opcode,
            SyncCreateFence,
            4,  # length = 4 words
            self.drawable,
            self.fence_id,
            self.initially_triggered,
        )


@dataclass
class DestroyFenceRequest:
    """SyncDestroyFence request (8 bytes)."""

    opcode: int
    fence_id: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I",
            self.opcode,
            SyncDestroyFence,
            2,  # length = 2 words
            self.fence_id,
        )


@dataclass
class AwaitFenceRequest:
    """SyncAwaitFence request with variable number of fence IDs."""

    opcode: int
    fence_ids: list[int]

    def to_bytes(self, byte_order: str = "<") -> bytes:
        n = len(self.fence_ids)
        length = 1 + n  # 1 word header + n words of fence IDs

        header = struct.pack(
            f"{byte_order}BBH",
            self.opcode,
            SyncAwaitFence,
            length,
        )

        payload = b""
        for fid in self.fence_ids:
            payload += struct.pack(f"{byte_order}I", fid)

        return header + payload


@dataclass
class QueryAlarmReply:
    """xSyncQueryAlarmReply (40 bytes total).

    typedef struct {
        BYTE         type;
        CARD8        unused;
        CARD16       sequenceNumber;
        CARD32       length;
        XSyncCounter counter;
        CARD32       value_type;
        INT32        wait_value_hi;
        CARD32       wait_value_lo;
        CARD32       test_type;
        INT32        delta_hi;
        CARD32       delta_lo;
        BOOL         events;
        BYTE         state;
        BYTE         pad0;
        BYTE         pad1;
    } xSyncQueryAlarmReply;
    """

    sequence: int
    counter: int
    value_type: int
    wait_value_hi: int
    wait_value_lo: int
    test_type: int
    delta_hi: int
    delta_lo: int
    events: bool
    state: int

    @classmethod
    def from_bytes(cls, data: bytes, byte_order: str = "<") -> "QueryAlarmReply":
        if len(data) < 40:
            raise ValueError(f"QueryAlarmReply requires 40 bytes, got {len(data)}")

        sequence = struct.unpack_from(f"{byte_order}H", data, 2)[0]
        counter = struct.unpack_from(f"{byte_order}I", data, 8)[0]
        value_type = struct.unpack_from(f"{byte_order}I", data, 12)[0]
        wait_value_hi = struct.unpack_from(f"{byte_order}i", data, 16)[0]
        wait_value_lo = struct.unpack_from(f"{byte_order}I", data, 20)[0]
        test_type = struct.unpack_from(f"{byte_order}I", data, 24)[0]
        delta_hi = struct.unpack_from(f"{byte_order}i", data, 28)[0]
        delta_lo = struct.unpack_from(f"{byte_order}I", data, 32)[0]
        events = bool(struct.unpack_from(f"{byte_order}B", data, 36)[0])
        state = struct.unpack_from(f"{byte_order}B", data, 37)[0]

        return cls(
            sequence=sequence,
            counter=counter,
            value_type=value_type,
            wait_value_hi=wait_value_hi,
            wait_value_lo=wait_value_lo,
            test_type=test_type,
            delta_hi=delta_hi,
            delta_lo=delta_lo,
            events=events,
            state=state,
        )
