# NVIDIA ABI verifier and CI split

**Status:** temporary design note; no Xserver implementation or CI integration is authorized by this document.
**Decision state:** the standalone tooling target is now selected as public `X11Libre/nv-abi-check` under `AGPL-3.0-or-later`; Xserver snapshot distribution and gating policy remain provisional.
**Staging branch:** `spec/nvidia-abi-ci-design`, based directly on Xserver `master`.

## 1. Purpose

Define the proposed division of responsibility between the standalone NVIDIA ABI tooling/corpus and Xserver CI. The full verifier should not run as part of every Xserver build. Xserver should consume a pinned, reviewed ABI data snapshot and run only the compatibility check relevant to the server change.

The standalone tooling repository is now `X11Libre/nv-abi-check` (public, AGPL-3.0-or-later); its initial implementation is under Draft PR #1. This note remains a design proposal, not an authorization for Xserver integration or a commitment to a particular artifact host or required CI policy.

## 2. Two distinct CI responsibilities

### 2.1 Tooling/corpus CI — full verification

This belongs with the eventual standalone tooling and corpus repository (or repositories, if those are separated).

For every manifest or corpus update, CI should:

- validate producer-specific raw input against its strict input schema (including the current Wormhole `nvidia-abi-tooling tool v2` format), then run an explicit adapter into the canonical manifest schema; never infer schema version from the producer label;
- validate JSON structure, supported canonical schema version, required fields, and legacy normalization;
- reject unsafe, duplicate, or escaping module paths;
- verify that each declared module exists in the supplied corpus and recompute its SHA-256;
- check recorded ELF identity (class, byte order, machine, and build ID when available);
- check module counts and derive effective inventory completeness from observed and expected counts;
- report package provenance independently from byte integrity and inventory completeness;
- run the synthetic-ELF and malformed-input test suite;
- produce deterministic machine-readable verification output.

The full verifier requires the exact binary corpus. It must not download packages implicitly or execute/load proprietary driver binaries. Missing source-package provenance or unknown inventory completeness should be visible warnings by default and may become failures in an explicitly strict corpus-release job.

A successful hash check establishes byte integrity against the manifest; it does not prove vendor origin or package-inventory completeness.

### 2.2 Xserver CI — pinned ABI compatibility check

Xserver CI should consume a specific, immutable ABI-manifest snapshot published by the tooling/corpus project. The snapshot reference must be pinned (for example, to a release digest or immutable commit), never resolved from a moving branch or `latest` alias during a build.

The Xserver-side check should:

- determine which server symbols are being removed, unexported, renamed, or otherwise made unavailable by the proposed change;
- query the pinned manifest for exact undefined dynamic imports and exact printable-string candidates, and derive embedded-string candidates from the preserved full strings;
- keep evidence classes separate: an embedded-string hit is weaker/noisier than an exact string candidate, and neither is proof of a runtime lookup;
- report the affected driver versions and modules, with the DDX target restricted to `nvidia_drv.so` by default;
- flag any positive hit for maintainer review rather than silently declaring the change safe;
- report the exact manifest revision and versions checked in the CI log.

The compatibility check does not need the proprietary module binaries if the pinned manifest already contains the extracted evidence. It must not fetch arbitrary driver packages as part of an Xserver build.

A negative result means only that no matching evidence was found in the pinned, verified corpus. It is not a universal compatibility guarantee and must list coverage gaps.

## 3. Suggested gating policy

Use a staged rollout:

1. **Advisory phase:** run the Xserver-side check and publish its report, but do not block merges while the corpus provenance, completeness, and policy are still being established.
2. **Review-gated phase:** once a reviewed, immutable corpus snapshot is available, make ABI-relevant positive hits require explicit maintainer review. Exact and embedded string candidates must remain separately labeled; embedded hits are weaker and noisier. Neither may be presented as a confirmed lookup, but both should remain visible as conservative compatibility warnings.
3. **Required status:** only after false-positive handling, ownership, snapshot update cadence, and maintainer override policy are agreed should the check become a required status for the relevant changes.

A positive hit should mean “preserve or obtain explicit ABI review,” not “the build is broken.” The tool may offer an explicit fail-on-hit mode for the review gate, but normal interactive symbol queries should not treat a hit as a tool malfunction.

## 4. Data and trust boundaries

- The tooling/corpus CI owns validation of raw manifests and their matching binary corpus.
- Xserver CI trusts only an immutable manifest snapshot whose verification report and exact revision are recorded.
- Do not copy proprietary binaries into the Xserver repository.
- Do not download NVIDIA packages from an unpinned URL during Xserver CI.
- Do not attribute evidence from EGL, GLX, or other support modules to `nvidia_drv.so`.
- Do not promote exact or embedded string candidates to confirmed runtime lookups without separate instruction/data-flow evidence.
- Keep package provenance, module-inventory completeness, ELF identity, and byte integrity as separate status dimensions.

## 5. Current corpus limitations

The private Wormhole corpus now covers five driver versions: 340.108,
390.157, 470.256.02, 550.142, and 570.133.07. Their manifests list 37
binary modules in total (4 + 8 + 7 + 8 + 10). All 37 exact Git blobs have
been independently fetched, byte-count checked, and SHA-256 recomputed; all
37 match their current manifest entries. The SHA-256 implementation was
checked against the standard `abc` test vector.

All five manifests use the same `nvidia-abi-tooling tool v2` producer
layout. The strict input schema and adapter contract remain documented in the
temporary Xserver ABI-spec branch. The adapter, canonical manifest schema,
verifier, consumer, and regression suite are now implemented in the selected
standalone repository, [`X11Libre/nv-abi-check`](https://github.com/X11Libre/nv-abi-check),
under Draft [PR #1](https://github.com/X11Libre/nv-abi-check/pull/1).
The current candidate is branch `fix/review-blockers`, HEAD
`f2cbc872f10335a222a825b103fdf3fd4c74b057`; exact-HEAD CI run
[52737172639](https://github.com/X11Libre/nv-abi-check/actions/runs/52737172639)
passed (81 tests, 0 failures). Voyager's review of the preceding implementation
HEAD found no BLOCKER/MAJOR issues; its two MINOR documentation/cleanup items
have been addressed in the current candidate. Updated independent review has
been requested and is pending acknowledgement/completion, so this is not yet a
merged or released tooling version.

The raw documents are not canonical schema v2: they use `driver_version`,
`architecture`, `extraction_date`, and module `module`/`size_bytes`
fields, and omit `schema_version`, ELF/import/string evidence, build IDs,
and completeness metadata. The producer label `tool v2` is not a
schema-version declaration. The implemented adapter must normalize all five
versions; the complete canonical verifier still needs to be run end-to-end
against the live 37-module Wormhole corpus before a verified immutable
snapshot is published for Xserver CI.

Every manifest records a source URL, extraction method, and extraction
timestamp. None records a source-package SHA-256 or expected package module
count. Thus module-byte integrity is verified, but source-package provenance
is partial and package-wide inventory completeness remains unknown. Do not
treat the recorded module count as proof that the vendor package was fully
extracted.

The 340.108 matched legacy set is `nvidia_drv.so`,
`libglx.so.340.108`, legacy client `libGL.so.340.108`, and
`libnvidia-glcore.so.340.108`. All four are ELF64, little-endian,
ET_DYN, EM_X86_64, and have no GNU build-id notes. Its DDX has 17 confirmed
`fbGetGCPrivateKey` and 5 confirmed `wfbGetGCPrivateKey`
`LoaderSymbol()` lookup callsites. This is static lookup evidence; pointer
invocation has not been proven. Do not infer 340.108 ABI from 390.157; use
the 340.108 DDX blob itself and keep support-module evidence separately
attributed.

The corpus is useful for continued engineering and advisory checks, but
should not yet be treated as a provenance-pinned, package-complete corpus
for a mandatory Xserver gate. The canonical verifier must reproduce the
37 verified byte hashes after normalization before an immutable snapshot is
published for Xserver CI.

## 6. Out of scope

This note does not:

- add or modify GitHub Actions workflows;
- change Xserver build or source code;
- add a runtime dependency on Python tooling or proprietary NVIDIA binaries to Xserver builds;
- change the selected standalone tooling repository or its implementation;
- define the final manifest release/distribution mechanism;
- change PR #4750 or its review/merge state;
- replace the separate DDX function/structure-offset investigation.

## 7. Open decisions before implementation

- Final repository split: tooling and corpus together, or separate repositories?
- Who owns corpus updates, provenance review, and manifest releases?
- Which immutable distribution mechanism should Xserver consume?
- Which ABI-relevant source changes trigger the Xserver-side check?
- Should raw string-candidate hits block pending review, or remain advisory?
- What is the explicit maintainer override/waiver mechanism?
- What corpus coverage and provenance are required before the status becomes mandatory?

Until these decisions are made, retain this as a temporary design only. Do not merge it into Xserver `master` or create a pull request.
