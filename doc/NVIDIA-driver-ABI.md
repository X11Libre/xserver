<!--
SPDX-License-Identifier: MIT
Copyright (c) 2026 Enrico Weigelt, metux IT consult
-->

# NVIDIA proprietary DDX ABI: public structure dependencies

This document records public Xserver structure fields that have been matched
to accesses in the proprietary NVIDIA Xorg DDX. The findings are static
instruction/data-flow evidence from the exact binaries listed below. They are
not runtime observations and do not establish that every supported driver
version follows the same path.

The comments added to public headers are documentation only. This change does
not alter structure layout, field types, allocation, or behavior.

## Evidence set

| DDX version | SHA-256 of `nvidia_drv.so` |
|---|---|
| 390.157 | `60905ea80af8ac114cd251a5595987fd7b8ce4c0d5cbbd4bba138e9128740913` |
| 470.256.02 | `3a6be89d2b598b99ca707f26c9ab142e25d5122d116770998f3eb372430f3d43` |
| 550.142 | `a6f3c4ac22d927993d3b87d8341416990243cace0f89031e9b923c1c35d9ad3b` |
| 570.133.07 | `41d6680d0605a22b1ed3d10af1b6a6d8cc70d01323a6fdfcedd44f139404d63c` |

The 340.108 DDX has only a targeted lookup check in the current corpus; it is
not included in the structure-field mappings below.

## Confirmed or strongly supported fields

| Public structure / field | Binary offset | DDX versions | Evidence and confidence |
|---|---:|---|---|
| `DevPrivateKeyRec.offset` | `+0x00` | 550.142, 570.133.07 | After registering a zero-sized `PRIVATE_SCREEN` key, the DDX adds this offset to its ScreenPtr private-storage base to locate the pointer slot. STATIC. |
| `DevPrivateKeyRec.size` | `+0x04` | 550.142, 570.133.07 | The DDX checks this member; size zero selects pointer-private semantics and causes it to dereference the slot. STATIC. |
| `ScreenRec.myNum` | `+0x00` | 390.157 | The DDX reads the first dword from a ScreenPtr-like callback base as a screen index. This is strongly consistent with `myNum`, but the complete caller chain remains open. STATIC, provisional field attribution. |
| `ScrnInfoRec.pScreen` | `+0x10` | 470.256.02 | A bridge path receives a `ScrnInfoRec *` and loads the `ScreenPtr` from this member. STATIC. |
| `ScrnInfoRec.scrnIndex` | `+0x18` | 390.157, 470.256.02 | Setup/callback paths read this value as the screen index. In 390 it is corroborated by accesses to `driverPrivate` and `vtSema` on the same base. STATIC. |
| `ScrnInfoRec.name` | `+0x110` | 550.142, 570.133.07 | The DDX compares the string at this member with `NVIDIA\0` before returning the private pointer. STATIC. |
| `ScrnInfoRec.driverPrivate` | `+0x118` | 550.142, 570.133.07 | The same guard reads and returns this member; later handlers use it as the per-screen NVIDIA private-state pointer. STATIC. |
| `ScrnInfoRec.drv` | `+0x128` | 550.142, 570.133.07 | The DDX follows this pointer to its driver descriptor, which it treats as an NVIDIA-extended record. STATIC. |
| `ScrnInfoRec.vtSema` | `+0x380` | 390.157 | Setup code reads this flag on the same base already corroborated by `scrnIndex` and `driverPrivate`. STATIC. |
| `ScrnInfoRec.PointerMoved` | `+0x410` | 390.157, 470.256.02; 550.142/570.133.07 candidate | 390/470 wrapper argument flow matches `xf86PointerMovedProc(ScrnInfoPtr, int, int)` and the 390 setup base is corroborated by adjacent known `ScrnInfoRec` fields. 550/570 callback shape matches, but caller-side base confirmation is pending. STATIC; strong for 390/470, provisional for 550/570. |
| `ScrnInfoRec.PMEvent` | `+0x418` | 550.142, 570.133.07; 470.256.02 strongly supported | 550/570 wrappers preserve the `pmEvent` and `Bool` arguments, load `driverPrivate` from the same `ScrnInfoRec *`, and temporarily replace this callback. 470's event-range dispatch is a strong PMEvent match, but its base provenance is less complete. |
| `ScreenRec.numDepths` | `+0x14` | 550.142, 570.133.07 | The DDX reads this offset on a per-screen object whose prefix matches a `ScreenRec`. The complete object type/layout is not yet proven; the header comment intentionally preserves that qualification. STATIC, strong prefix match. |
| `ScreenRec.allowedDepths` | `+0x18` | 550.142, 570.133.07 | Same ScreenRec-compatible prefix evidence as `numDepths`; exact complete layout remains unproven. STATIC, strong prefix match. |

For 550/570, the DDX registers a zero-sized `PRIVATE_SCREEN` key (550 key
address `0x72b440`, 570 key address `0x759480`). The two `DevPrivateKeyRec`
fields above are directly read by the DDX; the per-screen slot is used to hold
a pointer to its private record.

The existing `ScreenRec.reserved_for_nvidia_470_and_390` member, when
`CONFIG_LEGACY_NVIDIA_PADDING` is enabled, is an explicit legacy compatibility
slot for the 390/470 DDX. The existing contract says the slot must remain
`NULL`; it is not a general-purpose driver-private field.

## Deliberately not assigned to public fields

Several binary accesses are real but cannot yet be mapped safely to named
members of the current public structures:

- The 390/470 DDX uses callback slots at `ScreenPtr + 0x3f8` and
  `ScreenPtr + 0x418`. The public `ScreenRec` layout candidates do not explain
  both slots as ordinary public callback members. Their field names remain
  UNKNOWN.
- The 550/570 DDX uses `ScreenPtr + 0x3f0` as its `PRIVATE_SCREEN` storage
  base and has a callback cluster around `+0x298`, `+0x2c8`, `+0x330`,
  `+0x338`, `+0x3f8`, and `+0x400`. The nonuniform offsets relative to the
  stock upstream 21.1.3 `ScreenRec` layout mean that the exact target layout
  or an embedded operations object is still unresolved.
- The 550/570 DDX writes a callback at `ScrnInfoPtr + 0x4d0`. Its callback
  contract is known, but it is outside the mapped public members and must not
  be assigned a guessed `ScrnInfoRec` field name.
- No `DrawableRec` or `PixmapRec` member is annotated by this change; the
  current evidence set does not yet close those field-to-object mappings.

The 550/570 DDX also accesses offsets +`0x298` and +`0x2c8` on its
ScreenRec-compatible/vendor-private base. Those offsets match
`ChangeWindowAttributes` and `CopyWindow` only in a `PRIVATE_LAST=16` candidate;
the current public headers use `PRIVATE_LAST=17`, where the fields move to
+`0x2b0` and +`0x2e0`. They are deliberately not marked as public-field
dependencies until the vendor object's complete layout is established.

These omissions are intentional. A numeric offset, callback-shaped function,
or matching prefix is not sufficient to assign a public C field name.

## ABI maintenance rule

Treat `ScreenRec`, `ScrnInfoRec`, and other driver-visible structures as
binary interfaces. Do not insert, remove, reorder, or retype fields. Any
future extension requires a separate allocation-ownership and compatibility
audit; comments in this document or the headers do not make a layout change
safe.

Detailed instruction-level evidence and unresolved call chains are maintained
in the private analysis corpus at
`metux/wormhole-0/NVIDIA_DDX_ABI_ANALYSIS.md`.
