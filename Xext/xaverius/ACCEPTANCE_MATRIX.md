### Final State

| Item | Value |
|------|-------|
| **HEAD** | `d963e58ed2` (34 commits ahead of `wip/xaverius` at `9cc27e103`) |
| **Branch** | `wip/xaverius-nautilus` |
| **Build Status** | ✅ Clean (`ninja -C build-xaverius -Dwerror=true`, all targets link, exit 0) |
| **Unit Tests** | ✅ All 35 registry tests + 7 QV tests pass; pre-existing `signal_logging_test` FAIL unrelated to xaverius |
| **ABI-v1** | ✅ Conformant — header reconciled (uint32_t fields, const nested ops, typed callback signatures), fix verified by build + tests |
| **Scope Compliance** | ✅ No DDX discovery, no ScreenAttachment protocol, no new protocol handlers, no backend implementations, no history rewrites, no cosmetic changes. screen.c/dispatch.c untouched. |
| **Blockers** | Stage 2 BLOCKED — ModuleLease is an honest refcount object, NOT an independent loader pin (no such API exists in Xorg loader). `XaveriusModuleLeaseCreate(void*, XaveriusRegistryResult*)` returns lease* with `module_owner`; `Retain/Release` return `XaveriusRegistryResult` with classified overflow/duplicate/invalid handling. Role shutdown finalization (`XaveriusRegistryFinalizeModuleRoleShutdown`) implemented per spec. Permanent-role shutdown gate implemented: `XaveriusModuleRoleQuiesce` rejects permanent roles before `XaveriusRegistryBeginShutdown()`. No fake loader pin, no test_fixture flag, no test hooks in production. `XaveriusRegistryCreateInfo` has explicit `ddx_binding_preference_count` with validation. Focused tests added: overflow/no mutation, duplicate release (NULL check). Build clean `-Dwerror=true`. All 35 registry tests + 7 QV tests PASS. No exact-head CI yet for this commit. Verdict BLOCKED / NOT ACCEPTED pending owner review. |

---

**Sign-off:** Nautilus — acceptance matrix BLOCKED / NOT ACCEPTED pending owner review and exact-head CI.