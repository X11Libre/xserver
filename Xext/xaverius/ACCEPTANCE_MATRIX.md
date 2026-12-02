### Final State

| Item | Value |
|------|-------|
| **HEAD** | `6c25cb6be0` (43 commits ahead of `origin/wip/xaverius` at `9cc27e103`) |
| **Branch** | `wip/xaverius-nautilus` |
| **Build Status** | ✅ Clean (`ninja -C build-xaverius -Dwerror=true`, all targets link, exit 0) |
| **Unit Tests** | ✅ All 40 registry tests + 7 QV tests pass; pre-existing `signal_logging_test` FAIL unrelated to xaverius |
| **ABI-v1** | ✅ Conformant — header reconciled (uint32_t fields, const nested ops, typed callback signatures), fix verified by build + tests |
| **Scope Compliance** | ✅ No DDX discovery, no ScreenAttachment protocol, no new protocol handlers, no backend implementations, no history rewrites, no cosmetic changes. screen.c/dispatch.c untouched. |
| **Blockers** | **Stage 2: BLOCKED** — ModuleLease remains a refcount object only; no demonstrated independent loader pin or approved permanent-residency mechanism. Xorg loader `UnloadModule()` can call `TearDownProc` before `LoaderUnload()`, so `LoaderOpen` alone is insufficient. **Quarantine lifecycle: RESOLVED** — roles quarantined after PENDING/FAILURE can be finalized after later SUCCESS quiescence (if no dependent refs). RegistryFini explicitly quarantines PENDING/FAILURE roles during quiesce step. XaveriusRegistryFinalizeModuleRoleShutdown checks for dependent device/binding references before finalizing; quarantine preserved on failure. Tests updated: caller-reference contract respected (binding generation captured and binding removed before caller Release), quarantine preserved on dependent refs, quarantine cleared at finalize when no dependent refs remain. **ModuleRole API reconciled** — `XaveriusModuleRoleRetain/Release(role, role_generation)` return `XaveriusRegistryResult` with generation checking; DDX `retain_module_role`/`release_module_role` hooks remain exactly-once role-resource hooks at Create/Finalize only; server-side `caller_refcount` handles per-binding/caller references; `XaveriusModuleRoleCreate()` returns 1 caller-owned reference; `XaveriusModuleRoleRetain()` rejects after admission close and on overflow; `XaveriusModuleRoleAdmissionClose()` transitions admission + callback_admission_open atomically; `XaveriusModuleRoleQuiesce()` requires admission closed before DDX hook. Build clean `-Dwerror=true`. All 40 registry tests + 7 QV tests PASS. No exact-head CI run for 6c25cb6 yet; run 46895551521 (for 4691523899): FAILURE (unrelated signal_logging_test). |

---

**Sign-off:** Nautilus — Stage 2 BLOCKED, quarantine lifecycle resolved, test contract fixes applied, ModuleRole API reconciled, binding alloc/finalize guards fixed, accurate CI status reported.