# NVIDIA DDX ABI — temporary specification staging

**Status:** temporary documentation branch; not part of the X server implementation or build.

This directory stages the standalone NVIDIA proprietary-driver ABI tooling requirements while
the dedicated repository is being provisioned. The intended destination remains a separate
repository. These documents must be moved there before the tooling is treated as an Xserver
component.

## Documents

- [Tooling specification](TOOLING_SPEC.md) — command model, evidence classification, verification
  semantics, exit status, and acceptance tests.
- [Manifest schema](manifest.schema.json) — canonical JSON Schema for normalized versioned corpus manifests.
- [Wormhole producer input schema](wormhole-producer-manifest.schema.json) — strict input contract for the five uploaded `nvidia-abi-tooling tool v2` manifests; this producer format is not canonical schema v2.
- [Runtime-evidence schema](runtime-evidence.schema.json) — module-hash-bound records for separately reviewed lookup/invocation evidence.

## Authority and separation

The empirical binary investigation remains canonical in
[metux/wormhole-0/NVIDIA_DDX_ABI_ANALYSIS.md](https://github.com/metux/wormhole-0/blob/master/NVIDIA_DDX_ABI_ANALYSIS.md).
The current manifest metadata audit is recorded separately in
[metux/wormhole-0/nvidia/MANIFEST_AUDIT_2026-12-27.md](https://github.com/metux/wormhole-0/blob/master/nvidia/MANIFEST_AUDIT_2026-12-27.md).
The living ABI compatibility checklist remains in
[X11Libre/mpbt-workspace, nvidia-abi reference](https://github.com/X11Libre/mpbt-workspace/blob/mtx/agent-config/.claude/skills/nvidia-abi/reference.md).

Do not copy the DDX function/offset ledger into this directory. It is maintained by a separate
analysis session and contains version-specific binary evidence. This tooling specification only
defines how symbol evidence and corpus integrity are represented and checked.

No proprietary driver binaries are stored here. Manifests may contain hashes and extracted
metadata only. Do not add binary blobs, credentials, downloaded installers, or runtime dumps.

## Branch lifecycle

Current staging branch: `spec/nvidia-ddx-abi`, based on Xserver `master`.

This branch is temporary. Do not merge it into Xserver master, create a pull request, or integrate
it into the server build. When the standalone repository exists, transfer these documents with
history/provenance and remove this staging branch only after the destination is verified.
