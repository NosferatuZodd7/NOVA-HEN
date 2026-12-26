# NOVA Runtime: capability feasibility and roadmap (proposal)

**Status: proposal for the maintainer's approval.** No code for any capability in this document is written until the maintainer approves it. This is a desk study of the payload SDKs that NOVA pins (headers, link stubs, samples) and of other providers' source code. Nothing was run on a PS4 or a PS5. Every statement below says "declared", "exported" or "used by <provider>". None of it says "works", "tested" or "validated".

Scope: services that the NOVA Runtime offers to the maintainer's own apps (OrbisLink desktop, OrbisLinkTV) over the NOVA Bridge. NOVA is a payload that runs on a console already in homebrew state through some activator (GoldHEN, etaHEN, nexHEN or another). It patches, exploits and bypasses nothing. Install and uninstall are assessed only for the maintainer's homebrew and the user's own content.

Study date: 2026-12-11. Inputs: research per capability cluster (packages, system, data, Remote Play), then an independent verification pass on every cell. The verification corrections are applied below.

## 1. Classes

| Class | Meaning |
|---|---|
| **A** | Possible with the public API of the payload SDK that NOVA pins. Just not done yet. |
| **B** | Possible, with limitations. The limitations are named per console and firmware. |
| **C** | Needs one of: touching the activation engine, bypassing signatures or DRM, private undocumented APIs, or console keys. **C stays out of the project.** |

"Public API of the payload SDK" means what the pinned SDK release declares in its headers or exports from its link stubs. Suppose NOVA would have to declare or resolve a function itself because the pinned SDK neither declares nor stubs it. That is not public SDK API, and it is C, unless the SDK's own docs or samples document that mechanism for that function (then B).

Two consequences shape everything below.

- **No `sce*` function is declared in any header.** The pinned SDKs declare no `sce*` function in their public headers (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:84, "declare no `sce*` function in their public headers"). So every `sce*` function in this document is public only because a link stub exports it. To call one, NOVA writes its own prototype. The SDK's own samples do exactly that for stub-exported functions (ps4-payload-sdk v0.9: samples/browser/main.c:27, `int sceSystemServiceLaunchWebBrowser(const char *uri, void*);`).
  - Exported, with the prototype declared by an SDK sample: treated as documented (A is possible).
  - Exported, with the prototype known only from a reference provider: B at best.
- **NOVA's own rule is stricter.** It reads: "a function declared in a public SDK header" (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:103-104). Under that rule only the parts built on POSIX qualify: files, kernel-log reading, and copies of save containers. Every other item in this proposal needs that rule changed first. See open question 1 (§8).

Sometimes a weaker, separate capability would land in a different class from the one asked. It is named as a "proxy" and kept apart from the class of the capability itself.

## 2. Sources

| Name | Version / commit | Checksum | Role |
|---|---|---|---|
| ps4-payload-sdk | v0.9 release, `ps4-payload-sdk.zip` | sha256 `3190e88255a72161e5ce2f22a8ae8f638a2c5a9d1ff1e0209ed692d36b4d9ec5`, verified (recorded in NOVA-HEN: docs/BASELINE_BUILDS.md:66) | Primary: pinned by NOVA. Headers `target/include`, link stubs `target/lib`, samples `samples/` |
| ps5-payload-sdk | v0.50 release, `ps5-payload-sdk.zip` | sha256 `2993a69e52fea04a32bf1753318fc60b3f918ab635bdf946870e7d1849557bb2`, verified (NOVA-HEN: docs/BASELINE_BUILDS.md:67) | Primary: pinned by NOVA. Same layout |
| ps-payload-sdk source | commit b592afb | none | Secondary, context only. Not what NOVA pins |
| ps5-payload-sdk source | commit 6dfb63e | none | Secondary, context only. Not what NOVA pins |
| nexHEN | commit 0b15de9 | none | Reference provider (GPL, read only) |
| etaHEN | commit dafa13b | none | Reference provider (GPL, read only) |
| ps4_remote_pkg_installer | commit f128341 | none | Reference provider (read only; an app, not a payload) |
| ProsperoMgr | commit 231363b | none | Reference provider (read only) |
| GoldHEN public repo | commit 3bb36e7 | none | Reference: binaries, README and changelog only, no source |
| NOVA-HEN | commit 343f9cb (clean tree) | none | Subject: docs/COMPATIBILITY_MATRIX.md, docs/SECURITY_THREAT_MODEL.md, docs/ARCHITECTURE.md, source/platform/ps4, source/platform/ps5 |
| nova-sdk | commit 0ca5372 (clean tree) | none | Contract: docs/PROTOCOL.md (§5 capabilities, §6 methods and scopes, §7 jobs, §8 events), docs/PROVIDER.md |

Citation conventions:

- **Paths.** A citation reads `<source>: <path>:<line>`, with the path relative to that source's root.
- **Link stubs** have no source lines, so the number after the colon means one of two things:
  - `<stub>.so:<n> (nm)` is row n of `nm -D --defined-only <stub>.so`.
  - `<stub>.so:<n> (idx)` is the symbol index n in `readelf --dyn-syms -W <stub>.so`.
  - The research used both tools, and each citation says which one. `crt1.o` and `libc.a` symbols are cited by `nm` without a number, and `strings` rows are marked `(strings)`.
- **Reference providers** are GPL code or untrusted downloads. An excerpt from them is at most a function or symbol name. Any other line is paraphrased and marked "(paraphrase)". No code from them is copied here.
- **Line numbers.** NOVA-HEN and nova-sdk line numbers are from the commits above. Several line numbers in the research inputs had shifted and are corrected; each cell's "Verification" says which.

## 3. Summary

| Capability | PS4 | PS5 | Reason, in one line |
|---|---|---|---|
| install | B | B | The system installer is stub-exported but declared in no header. PS4: local path only; a URL means NOVA downloads first, because BGFT is C. PS5: every reference provider changes its own process credentials before installing, so the rights the loader gives a payload are unproven. |
| uninstall | B | B | `sceAppInstUtilAppUnInstall` is stub-exported. Its prototype comes only from reference providers, the operation is destructive, and NOVA has no console confirmation yet. |
| installQueue | B | B | The queue is NOVA's existing JobManager. PS4 can watch an install but can cancel it only before hand-off, because system-side cancel exists only through BGFT (C). PS5 exports cancel, pause and resume, with prototypes known only from references. |
| restMode | B | B | `sceSystemStateMgrEnterStandby` is stub-exported, but providers disagree on its prototype. "Can it rest" can only combine the setting, the power state and NOVA's own jobs. |
| klog | B | B | The SDK only writes to klog. Reading `/dev/klog` uses declared POSIX calls but competes with the activator's klog server. Relaying 127.0.0.1:3232 is the low-impact route. |
| saves | B for opaque containers; contents out | B for opaque containers; contents out | POSIX listing and byte-for-byte copies of the user's own encrypted containers are possible. Mounting, decrypting, editing, re-signing or moving saves is out (§6). |
| files | B | B | Every POSIX call is declared and exported. Reach is set by the activator. The Bridge carries no file bytes in v1, and symlink checks are needed. |
| notify | **A** (stub + sample); exception under NOVA's header rule | **A** (stub + sample); exception under NOVA's header rule | Stub-exported and declared by the SDK's own samples: `hello_world` on both consoles, plus `notify` on PS5. Not declared in any pinned SDK header, so NOVA's header rule allows it only as a per-function exception: written evidence (§4.8), maintainer approval and a hardware test before release. |
| rpStreamable | **C** (proxy B) | **C** (proxy B) | No pinned function reports the per-screen prohibition state. PS5 exports only setters for it, and v0.9 has no Remote Play stub. A status-plus-focused-app proxy does not answer the question. |

Every cell was independently verified and every class was confirmed. Verification changed no class. No cell is unverified.

## 4. Per-capability findings

### 4.1 install

#### install, PS4: B

**Finding.**
- **What is exported.** v0.9 declares nothing for installing in any header. Its link stub `libSceAppInstUtil.so` exports the system installer entry points. Under this study's rule, that makes a local-path install through the system installer public SDK API.
- **Why B and not A.** No v0.9 header or sample gives a prototype or parameter structure. No reference provider in scope calls `sceAppInstUtilAppInstallPkg` on PS4: they use BGFT download tasks instead, and v0.9 does not stub BGFT.
- **URL installs.** A URL install stays B in one form only. NOVA downloads the .pkg itself (HTTP is stub-exported) into an allow-listed NOVA staging directory, then hands the local path to the installer.
- **Homebrew packages.** Homebrew and fPKG content is accepted only because the activator already set the console up for it.

**Evidence.**
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:78 (nm), `sceAppInstUtilInitialize`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:36 (nm), `sceAppInstUtilAppInstallPkg`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:42 (nm), `sceAppInstUtilAppInstallTitleDir`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:77 (nm), `sceAppInstUtilGetTitleIdFromPkg`. Useful to check a user-supplied pkg before installing it.
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:12 (nm), `sceAppInstUtilAppExists`
- ps4-payload-sdk v0.9: target/lib/libSceHttp.so:58 (nm), `sceHttpSendRequest`. NOVA could fetch a URL itself.
- ps4-payload-sdk v0.9: samples/hello_dlfcn/main.c:52, `dlopen("/system/common/lib/libSceRandom.sprx", RTLD_LAZY)`. The SDK documents run-time resolution only for libSceRandom, not for BGFT.
- ps4-payload-sdk v0.9: target/include/ps4/kernel.h:89, `uint32_t kernel_get_fw_version(void);`. Declared, but NOVA does not use kernel.h.
- ps-payload-sdk source @b592afb: sce_stubs/ps4/libSceBgft.c:30, `sceBgftServiceDownloadRegisterTask`. Context only: a BGFT stub exists in the newer, unpinned source.
- ps-payload-sdk source @b592afb: samples/shared/install_app/payload.c:30, `__ORBIS__`. Context only: a PS4 title-directory install sample exists only in the unpinned source.
- ps4_remote_pkg_installer @f128341: src/Makefile:17 (paraphrase: links another SDK's AppInstUtil and BGFT stubs).
- ps4_remote_pkg_installer @f128341: src/installer.c:399, `sceBgftDownloadRegisterTask`
- ps4_remote_pkg_installer @f128341: src/installer.c:386 (paraphrase: the URL goes into the BGFT task parameters).
- ps4_remote_pkg_installer @f128341: src/README:4 (paraphrase: lists kernel and ShellCore patches by the homebrew environment as a prerequisite).
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:611, `sceSysmoduleLoadModuleInternal`. Loads the BGFT module itself.
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:621, `sceBgftServiceIntDownloadRegisterTaskByStorageEx`. Resolved by name at run time; that would be private API for NOVA.
- nexHEN @0b15de9: src/README.md:71 (paraphrase: fake-PKG support relies on the activator's kernel component on both consoles).
- GoldHEN public repo @3bb36e7: src/README.md:25 (paraphrase: lists remote package install). Binary only, so its mechanism cannot be cited.
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:92, "not planned for v1: no declared installer API in the SDK". NOVA's current position is based on headers only and does not count stub exports.
- NOVA-HEN: docs/ARCHITECTURE.md:105, "All writes stay inside the NOVA data directory"
- nova-sdk: docs/PROTOCOL.md:323, "There is no shell, memory, process-control or arbitrary-path method"

**Absence search.**
- **Headers.** Ran `grep -rniE 'appinst|bgft|install|uninstall|pkg|package|download'` over target/include and target/include_common of v0.9, and of v0.50 for comparison. Every hit was in FreeBSD, libc++ or third-party headers. v0.9's console headers are only ps4/authid.h, kernel.h, klog.h and mdbg.h.
- **Headers and samples.** Ran `grep -rniE 'sceAppInst|sceBgft|AppInstUtil|bgft|LncUtil'` over the headers and samples of both pinned SDKs. There is no v0.9 hit; the only hit anywhere is the PS5 samples/install_app/payload.c.
- **Link stubs.**
  - Ran `nm -D --defined-only` on every v0.9 target/lib/*.so, filtered with `bgft|install|pkg|package|download|uninstall`.
  - Ran `strings -a | grep -i bgft` over every v0.9 stub.
  - The verifier added a byte-level `grep -rlai bgft` over v0.9 target, samples and ldscripts.
  - Result: no BGFT symbol or string in any v0.9 file.
- **Nearest existing.** `sceAppInstUtilAppInstallPkg` and `sceAppInstUtilAppInstallTitleDir`, both exported and undeclared. `sceFsMountGamePkg` in libSceFsInternalForVsh.so exists too, but it mounts a package and does not install it.

**Limitations.**
1. No prototype or parameter structure appears in any v0.9 header or sample. NOVA writes its own declarations, with nothing in the SDK to check them against.
2. No reference calls `sceAppInstUtilAppInstallPkg` on PS4. Its argument list, whether it accepts an fPKG from a payload process, and how it reports errors are all unknown.
3. Local path only. Installing straight from a URL (BGFT) is C. For a URL, NOVA must download the file first, which needs free space for the pkg plus the installed copy.
4. The path must sit under an allow-listed NOVA staging root, because the protocol has no arbitrary-path method (nova-sdk: docs/PROTOCOL.md:323).
5. The title-directory route writes into system app folders, outside the NOVA data directory (NOVA-HEN: docs/ARCHITECTURE.md:105), so it is out.
6. The reference installer notes a foreground requirement while registering (ps4_remote_pkg_installer @f128341: src/README:18, paraphrase). That applies to an app; whether anything similar applies to a payload is unknown.

**Activator dependency.**
- **Strong.** fPKG acceptance is state the activator set up beforehand (sources above).
- **Rights.** NOVA has only the rights the loader gives payloads (NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:15-17, "has whatever rights the activator gives payloads").
- **Refusals.** The capability must report `available:false` or a typed error when the console refuses, never a fake success (nova-sdk: docs/PROTOCOL.md:295, "never a fake success").

**Firmware.**
- **Pinned SDK.** v0.9 ships no README and claims no firmware range.
- **NOVA.** NOVA reports firmware as Unsupported (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:48 and :93).
- **Provider claims.** nexHEN claims PS4 4.74 to 14.04 (nexHEN @0b15de9: src/README.md:68). ps4_remote_pkg_installer claims any exploit on 4.5x and later (src/README:13, paraphrase).
- No firmware-specific behaviour of `sceAppInstUtilAppInstallPkg` on PS4 can be cited.

**How others do it.**
- **ps4_remote_pkg_installer.** A fake-signed app built against non-pinned stubs. It registers BGFT download tasks that carry a URL (src/installer.c:386, :399), and it uses a BGFT debug registration for patches (src/installer.c:402).
- **nexHEN.** On PS4 it loads the BGFT module (pkg_install.cpp:611), resolves the internal register functions by name (pkg_install.cpp:621, :623), and picks local or remote registration (pkg_install.cpp:816-817).
- **GoldHEN.** Binary only.
- None of them uses the `sceAppInstUtilAppInstallPkg` export that v0.9 ships.

**Verification.** Confirmed B. Corrections applied:
- The hello_dlfcn citation now uses samples/hello_dlfcn/main.c:52; the input had placed the sample under target/samples.
- NOVA-HEN and nova-sdk line numbers were updated.
- GPL excerpts were reduced to names.

The verifier also found:
- The nearest dialog-like export is `sceShellCoreUtilShowErrorDialog` (ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:19 (idx)). It is undocumented and is not a yes/no prompt.
- A console notice after the fact is documented by an SDK sample (ps4-payload-sdk v0.9: samples/hello_world/main.c:27, `int sceKernelSendNotificationRequest(int, notify_request_t*, size_t, int);`).

#### install, PS5: B

**Finding.**
- **What is exported.** v0.50 declares nothing for installing in its headers. Its stub `libSceAppInstUtil.so` exports Initialize, InstallByPackage, AppInstallPkg, AppInstallTitleDir, Install, StartInstall and RegisterDownload.
- **What the SDK documents.** The SDK's own `install_app` sample declares and calls `sceAppInstUtilInitialize` and `sceAppInstUtilAppInstallTitleDir` from a payload, with no credential change. That is the only install mechanism the SDK documents, and it installs an extracted title directory, not a .pkg.
- **How references install a .pkg.** For a user-supplied .pkg given as a path or URL, etaHEN, nexHEN and ProsperoMgr call the exported `sceAppInstUtilInstallByPackage` with structures they declare themselves. So the function is public by stub but documented only by references.
- **The open risk.** Every PS5 reference installs from a process that has changed its own credentials. NOVA will not do that. If the installer refuses the rights the loader gives a payload, install becomes C for NOVA. Only a hardware test can decide.

**Evidence.**
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:92 (nm), `sceAppInstUtilInitialize`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:94 (nm), `sceAppInstUtilInstallByPackage`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:36 (nm), `sceAppInstUtilAppInstallPkg`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:43 (nm), `sceAppInstUtilAppInstallTitleDir`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:99 (nm), `sceAppInstUtilRegisterDownload`. No reference uses it.
- ps5-payload-sdk v0.50: samples/install_app/payload.c:20, `int sceAppInstUtilInitialize(void);`
- ps5-payload-sdk v0.50: samples/install_app/payload.c:21, `int sceAppInstUtilAppInstallTitleDir(const char*, const char*, void*);`
- ps5-payload-sdk v0.50: samples/install_app/payload.c:28, `sceAppInstUtilInitialize()`. Called with no credential change; this is the only SDK-documented hint that loader-given rights might be enough, and it is not validated.
- ps5-payload-sdk v0.50: samples/install_app/payload.c:33, `sceAppInstUtilAppInstallTitleDir`. Installs a title directory under /user/app/, not a .pkg.
- ps5-payload-sdk v0.50: samples/install_app/Makefile:32, `-lSceAppInstUtil` in the sample's link set.
- ps5-payload-sdk v0.50: samples/install_app/Makefile:59, `--ptype fake`. The sample's app is fake-signed and relies on the activator.
- ps5-payload-sdk v0.50: samples/install_app/Makefile:71, `MTRW`. Remounts the system partition read-write over the activator's FTP service.
- ps5-payload-sdk v0.50: samples/install_app/Makefile:73, `MKD /system_ex/app/$(TITLE_ID)`. The title-directory route writes into system app folders.
- ps5-payload-sdk v0.50: target/lib/crt1.o (strings) row 150, `libSceBgft.sprx`. BGFT appears only as a module name, not as a stub.
- ps5-payload-sdk v0.50: target/include/ps5/kernel.h:108, `int32_t kernel_set_ucred_authid(pid_t pid, uint64_t authid);`. Declared, but it writes kernel credentials, and NOVA does not use kernel.h.
- ps5-payload-sdk source @6dfb63e: crt/rtld_sprx.c:93 (paraphrase: maps the BGFT module name; the SDK has no BGFT function stubs).
- etaHEN @dafa13b: src/Source Code/util/source/DirectPKGInstaller.cpp:107, `sceAppInstUtilInstallByPackage`. Declared by etaHEN itself, with its own structures.
- etaHEN @dafa13b: src/Source Code/util/source/DirectPKGInstaller.cpp:193 (paraphrase: the received URL is passed as a URI).
- etaHEN @dafa13b: src/Source Code/util/source/DirectPKGInstaller.cpp:113, `sceAppInstUtilGetContentIdFromPkg`. Not exported by v0.50.
- etaHEN @dafa13b: src/Source Code/util/source/main.cpp:191, `set_proc_authid`
- etaHEN @dafa13b: src/Source Code/util/source/main.cpp:272, `startDirectPKGInstaller`. The installer runs in a process that has changed its own credentials.
- etaHEN @dafa13b: src/README.md:81 (paraphrase: fself and fpkg support come from the activator's kernel component).
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:63, `AuthGuard`
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:220, `sceAppInstUtilInstallByPackage_f`. Called under that guard (:218).
- ProsperoMgr @231363b: src/source/helpers/prospero_pkgd.c:246, `elevate_self`
- ProsperoMgr @231363b: src/source/helpers/prospero_pkgd.c:407, `sceAppInstUtilInstallByPackage`
- ProsperoMgr @231363b: src/source/backend/src/jailbreak.cpp:42, `kernel_set_ucred_authid`. The backend that hosts the path-based call also changes its credentials.
- ProsperoMgr @231363b: src/source/backend/src/tile_pkg.cpp:66, `sceAppInstUtilAppInstallPkg`. Declared by ProsperoMgr itself. At :123 it falls back to InstallByPackage with a file URI (paraphrase).
- ProsperoMgr @231363b: src/source/backend/src/pkg_installer.cpp:798 (paraphrase: a rejected install leaves the installer library unusable in that process).
- ProsperoMgr @231363b: src/source/backend/src/pkg_installer.cpp:320 (paraphrase: PS5 packages wrap the PS4-style header in another container).
- NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:12-13, "no exploit, kernel patch, privilege escalation, sandbox escape, DRM or licence bypass, key extraction"
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:86, "`mdbg.h` and (PS5) `iommu.h`, which the NOVA Runtime does not use"

**Absence search.**
- **Headers.** Same grep as for PS4. Every hit was in FreeBSD, libc++ or third-party headers. The console headers are ps5/iommu.h, kernel.h, klog.h, mdbg.h, nid.h and payload.h, and none declares an installer function.
- **Samples.** The only hit is samples/install_app/payload.c:20-34.
- **Link stubs.**
  - Ran `nm -D --defined-only` over every target/lib/*.so, filtered with `bgft|install|pkg|package|download|uninstall`: no `sceBgft*` export.
  - `strings -a` finds `libSceBgft.sprx` only in crt1.o.
  - Ran `nm` over every v0.50 stub for `FromPkg|ContentId`: the only match is `sceAppInstUtilAppGetAddcontInfoByContentId`, so `GetContentIdFromPkg` is not exported. PS4 v0.9 exports `GetTitleIdFromPkg` instead.
- **Unpinned sources.** The unpinned ps-payload-sdk @b592afb has sce_stubs/ps5/libSceAppInstUtil.c but no libSceBgft.c.
- **Nearest existing.** InstallByPackage, AppInstallPkg, AppInstallTitleDir and RegisterDownload.

**Limitations.**
1. Only Initialize and AppInstallTitleDir have SDK-provided prototypes, and only inside a sample. The InstallByPackage structures are known only from GPL references, which may not be copied, so NOVA needs clean-room declarations.
2. **Rights.** All three references install from a process whose credentials they changed. NOVA will not change its credentials, so the installer may refuse it. In that case install is C for NOVA on PS5.
3. A rejected install may leave the installer library unusable in the calling process. NOVA is a single process, so one failure could disable install until NOVA restarts.
4. The only SDK-documented route installs a title directory. It needs writes into system app folders and a read-write remount, so it does not fit NOVA's storage rule (NOVA-HEN: docs/ARCHITECTURE.md:105).
5. **Formats.** The SDK shows only the title-directory layout. Whether PS4-format pkgs install on PS5 through this path is not shown.
6. A path source must sit under an allow-listed root. A URL source goes straight into InstallByPackage, according to the references, so it needs no staging.

**Activator dependency.**
- **Yes, twice.** First, fPKG acceptance is activator state. Second, the installer may require more process rights than the activator's ELF loader grants.
- **NOVA's position.** The references obtain those rights by changing their own credentials. NOVA will not (NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:15-17), so a refusal must surface as a typed error.

**Firmware.**
- **Pinned SDK.** v0.50 claims no firmware range. `kernel_get_fw_version` is declared (target/include/ps5/kernel.h:59), but NOVA does not use it.
- **ProsperoMgr's rule.** ProsperoMgr's install policy states a different installer rule below firmware 11: only a local package, under an authorization context that ProsperoMgr reaches by changing its credentials (src/source/backend/include/pkg_install_policy.h:25-28, paraphrase). Below firmware 11, the URL route may therefore be unavailable to NOVA.
- **Provider claims.** nexHEN claims PS5 "any with a kernel exploit" (nexHEN @0b15de9: src/README.md:69). etaHEN states no range for its installer.

**How others do it.**
- **etaHEN.** Declares InstallByPackage itself, puts the URL into the metadata and calls it, from a process that has changed its credentials (DirectPKGInstaller.cpp:107, :193, :200; util/source/main.cpp:191, :272).
- **nexHEN.** Loads libSceAppInstUtil and resolves the symbols itself (pkg_install.cpp:124, :144), then calls InstallByPackage under a credential change (:218-220).
- **ProsperoMgr.** Links `-lSceAppInstUtil` from this SDK (src/Makefile:72-77). It installs from a helper process that raised its own credentials (prospero_pkgd.c:246, :407), and uses AppInstallPkg with a file-URI fallback for tile packages (tile_pkg.cpp:66, :123).

**Verification.** Confirmed B. The verifier strengthened the rights caveat: all three references, not two, install from processes with altered credentials. The only counter-indication is the SDK sample, which calls the installer with no credential change.

Changes applied:
- **Red-line hygiene.** The credential-change detail is cut to one sentence. The authid constant and the pointer to the activator's installer-patch table were dropped.
- **Line numbers.** COMPATIBILITY_MATRIX.md:82 became :86, and the line numbers in the prose fields were updated.

The verifier also found dialog-like exports: `sceSystemModalDialogOpen` (ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:376 (idx)) and `sceImeDialogInit` (ps5-payload-sdk v0.50: target/lib/libSceImeDialog.so:3 (idx)). Both are undeclared and have no sample, and neither is a documented yes/no prompt.

### 4.2 uninstall

#### uninstall, PS4: B

**Finding.**
- **What is exported.** The v0.9 stub exports `sceAppInstUtilAppUnInstall`. It also exports variants for add-ons, patches and themes, and cancel helpers.
- **Documentation.** No header declares them and no sample uses them. The only reference that calls `sceAppInstUtilAppUnInstall` is ps4_remote_pkg_installer, an app built against other stubs, which passes a title id.
- **Why not C.** Removing an installed title involves no signature, DRM or key check.
- **Why B.** The prototype is known from one reference only. Whether a payload process may call it is unverified. And it is destructive, so it needs an ownership guard and an on-console confirmation that NOVA does not have today.

**Evidence.**
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:52 (nm), `sceAppInstUtilAppUnInstall`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:53 (nm), `sceAppInstUtilAppUnInstallAddcont`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:56 (nm), `sceAppInstUtilAppUnInstallPat`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:57 (nm), `sceAppInstUtilAppUnInstallTheme`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:5 (nm), `sceAppInstUtilAppCancelUnInstall`. Semantics undocumented.
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:6 (nm), `sceAppInstUtilAppCancelableUnInstall`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:7 (nm), `sceAppInstUtilAppCancelableUnInstallByUser`. Added by the verifier.
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:12 (nm), `sceAppInstUtilAppExists`
- ps4_remote_pkg_installer @f128341: src/installer.c:81, `sceAppInstUtilAppUnInstall`. Called with a title id.
- ps4_remote_pkg_installer @f128341: src/installer.c:120, `sceAppInstUtilAppUnInstallAddcont`
- ps4_remote_pkg_installer @f128341: src/installer.c:155, `sceAppInstUtilAppUnInstallPat`
- ps4_remote_pkg_installer @f128341: src/README:52-62 (paraphrase: remote uninstall endpoints keyed by title id).
- ps4_remote_pkg_installer @f128341: src/Makefile:17 (paraphrase: built as an app against another SDK's stubs).
- nexHEN @0b15de9: src/source/shellui/mono/source/options.cpp:89 and :319 (paraphrase: a ShellUI-resident URI that opens the system's patch-uninstall screen; it needs code inside ShellUI).
- NOVA-HEN: source/platform/ps4/ps4_platform.cpp:160, `return Outcome<bool>::ok(false);  // no console approval UI: privileged scopes are never granted`
- nova-sdk: docs/PROTOCOL.md:163-165, "`MANAGE_PLUGINS` and `ADMIN_OPERATIONS` are never granted by default ... A provider that has no way to ask never grants them."
- ps4-payload-sdk v0.9: samples/hello_world/main.c:27, `int sceKernelSendNotificationRequest(int, notify_request_t*, size_t, int);`. A sample-documented notice that can be shown after a removal.

**Absence search.**
- **Headers and samples.** Ran `grep -rniE 'uninst|UnInstall|appinst|psappinst'` over target/include, target/include_common and samples/ of v0.9: no console-specific hit.
- **Link stubs.** Ran `nm -D --defined-only` over every v0.9 stub. Uninstall-related exports exist only in libSceAppInstUtil.so, at rows 5-7 and 52-58.
- **References.** Ran `grep -rni uninstall` over the references. nexHEN has no payload-side uninstall; its only hits are the two ShellUI URIs above.
- **Nearest existing.** `sceAppInstUtilAppUnInstall`, exported and undeclared.

**Limitations.**
1. The prototype (a title-id string) comes from one reference only. There is no header or sample.
2. The call would come from a payload-loader process, not an app, so the rights it needs are unverified.
3. Game/app, add-on, patch and theme removal are separate functions. NOVA must choose the function and validate the target type.
4. Irreversible. No in-scope source says whether save data or other user data is affected.
5. NOVA cannot prove that a title is the user's own content. The practical guard is to remove only titles that NOVA itself installed, recorded in /data/nova.
6. The cancel-uninstall exports have undocumented semantics.

**Activator dependency.** Weak. No signature check is involved, but NOVA has only the rights the loader gives payloads (NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:15-17). If those rights are too low, the call fails and NOVA must report the failure, not work around it.

**Firmware.** v0.9 claims no range. ps4_remote_pkg_installer claims any exploit on 4.5x and later for the whole tool (src/README:13, paraphrase). No source gives a firmware-specific note on uninstall.

**How others do it.**
- **ps4_remote_pkg_installer.** Checks `sceAppInstUtilAppExists`, then calls the game, add-on, patch and theme removal functions (src/installer.c:81, :120, :155, :189, :224), exposed as HTTP endpoints.
- **nexHEN.** No payload-side uninstall. It only opens the system's own patch-uninstall screen from ShellUI-resident code, which is activator machinery.
- **GoldHEN.** Lists no uninstall feature.

**Verification.** Confirmed B. Corrections applied:
- nova-sdk PROTOCOL.md:117 became :163-165, the never-default rule.
- The ADMIN_OPERATIONS meaning is now cited at nova-sdk: docs/PROTOCOL.md:302-303, where `auth.devices.*` is device management, so that scope does not fit uninstall.
- The verifier added the row 7 export and the second nexHEN ShellUI URI (options.cpp:319).

#### uninstall, PS5: B

**Finding.**
- **What is exported.** The v0.50 stub exports `sceAppInstUtilAppUnInstall` and several variants: AppUnInstall2, ForRemote, ForRemote2, ForMultiInstall, Types, Addcont, Pat, Theme, and AppCancelUnInstall. No header declares them and no sample uses them.
- **References.** ProsperoMgr calls `sceAppInstUtilAppUnInstall(title_id)`, but only inside a helper process that has already raised its own credentials. etaHEN and nexHEN have no payload-side uninstall; they open the system's patch-uninstall screen from code inside ShellUI.
- **Why B.** Uninstall crosses no signature or DRM line, so it is not C. It is B because the prototype comes only from a reference, and that reference's only caller runs with elevated credentials NOVA will not take.

**Evidence.**
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:53 (nm), `sceAppInstUtilAppUnInstall`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:54 (nm), `sceAppInstUtilAppUnInstall2`. Semantics undocumented.
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:57 (nm), `sceAppInstUtilAppUnInstallForRemote`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:58 (nm), `sceAppInstUtilAppUnInstallForRemote2`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:56 (nm), `sceAppInstUtilAppUnInstallForMultiInstall`. Added by the verifier.
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:61 (nm), `sceAppInstUtilAppUnInstallTypes`. Added by the verifier.
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:55 (nm), `sceAppInstUtilAppUnInstallAddcont`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:59 (nm), `sceAppInstUtilAppUnInstallPat`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:5 (nm), `sceAppInstUtilAppCancelUnInstall`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:10 (nm), `sceAppInstUtilAppExists`
- ProsperoMgr @231363b: src/source/helpers/prospero_pkgd.c:86, `sceAppInstUtilAppUnInstall`. Declared by ProsperoMgr itself.
- ProsperoMgr @231363b: src/source/helpers/prospero_pkgd.c:519, `sceAppInstUtilAppUnInstall`. Called inside the elevated helper.
- ProsperoMgr @231363b: src/source/helpers/prospero_pkgd.c:246, `elevate_self`. The helper raises its credentials at start.
- ProsperoMgr @231363b: src/README.md:61 (paraphrase: its library view offers uninstall).
- etaHEN @dafa13b: src/Source Code/shellui/src/HookFunctions.cpp:3117 (paraphrase: a ShellUI-resident URI that opens the system's patch-uninstall screen).
- nexHEN @0b15de9: src/source/shellui/mono/source/options.cpp:89 and :319 (paraphrase: same kind of URI, also from ShellUI).
- ps5-payload-sdk v0.50: samples/notify/main.c:53, `"actionType": "DeepLink"`. An SDK-documented notification action that the user activates on the console; the sample deep-links to a settings page (:56).
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:376 (idx), `sceSystemModalDialogOpen`. Undeclared, semantics unknown, not a documented yes/no prompt.
- NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:16, "has whatever rights the activator gives payloads; the NOVA Runtime does not try"
- NOVA-HEN: source/platform/ps5/ps5_platform.cpp:150, `return Outcome<bool>::ok(false);  // no console approval UI: privileged scopes are never granted`

**Absence search.**
- **Headers and samples.** Ran `grep -rniE 'uninst|appinst|psappinst'` over the v0.50 headers and include_common: nothing. Over samples, only install_app matched.
- **Link stubs.** `nm` lists uninstall-related exports at rows 5 and 53-61 of libSceAppInstUtil.so.
- **References.** Ran `grep -rnE 'sceAppInstUtilAppUnInstall'` over etaHEN, nexHEN and ProsperoMgr: only ProsperoMgr matches (prospero_pkgd.c:86, :519).
- **Nearest existing.** `sceAppInstUtilAppUnInstall`, exported and undeclared.

**Limitations.**
1. The prototype comes from one reference only.
2. The only payload-side caller runs with raised credentials, so a call from NOVA under loader-given rights is unverified and may be refused.
3. The differences between the variants are undocumented.
4. Irreversible, and no source says what happens to saves or other user data.
5. Ownership cannot be proven. The practical guard is to remove only titles that NOVA itself installed.
6. The ShellUI URI route would bring up the system's own confirmation screen, but it needs code inside ShellUI, which is out of scope.

**Activator dependency.** Indirect. No signature check is involved, but whether the console accepts the call probably depends on the process rights that the activator's loader grants.

**Firmware.** v0.50 claims no range. No firmware-specific note on uninstall is citable.

**How others do it.**
- **ProsperoMgr.** A dedicated helper raises its credentials, then answers an uninstall command by validating the title id and calling `sceAppInstUtilAppUnInstall` (prospero_pkgd.c:246, :514-519).
- **etaHEN and nexHEN.** No payload-side call; both use the ShellUI route.

**Verification.** Confirmed B. Changes applied:
- **Red-line hygiene.** The listing of the credential fields ProsperoMgr raises is trimmed to "credential elevation through kernel writes; NOVA excludes it".
- **Variants.** The verifier added the ForMultiInstall and Types variants.
- **Consent question.** The verifier raised a point the researcher missed: the SDK-documented notification deep link (samples/notify/main.c:53, :56) might hand the user to a system screen. Whether a deep link can reach the system's uninstall flow is unverified, and the URI scheme is known only from ShellUI-resident references. It is listed as an open question, not a recommendation.

### 4.3 installQueue

#### installQueue, PS4: B

**Finding.**
- **The queue exists already.** It is NOVA-side and generic: JobManager keeps queued and running jobs with progress, `job.*` events and cooperative cancel, exposed as `jobs.get`, `jobs.list` and `jobs.cancel`.
- **Watching an install.** v0.9 stub-exports progress and status queries, all undeclared, whose structures are known from no in-scope source.
- **No system-side control.** v0.9 exports no install cancel, pause or resume; its only cancels are for uninstall, move and size queries. Both PS4 references stop, pause and unregister installs through BGFT, which v0.9 does not stub, so system-side cancel is C.
- **What NOVA can do.** Queue several installs, hand them to the system one at a time, and report progress. It can cancel only the items it has not handed over yet.

**Evidence.**
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:71 (nm), `sceAppInstUtilGetInstallProgress`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:72 (nm), `sceAppInstUtilGetInstallProgressInfo`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:18 (nm), `sceAppInstUtilAppGetAppInstallStatus`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:43 (nm), `sceAppInstUtilAppIsInInstalling`
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:19 (nm), `sceAppInstUtilAppGetAppInstallStatusByAppInfo`. Added by the verifier.
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:73 (nm), `sceAppInstUtilGetInstallProgressInfoForMultiDisc`. Added by the verifier.
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:5 (nm), `sceAppInstUtilAppCancelUnInstall`. The install-related cancel exports concern uninstall, move and size, never install.
- ps4_remote_pkg_installer @f128341: src/installer.c:481, `sceBgftDownloadStopTask`
- ps4_remote_pkg_installer @f128341: src/installer.c:666, `sceBgftDownloadGetProgress`
- ps4_remote_pkg_installer @f128341: src/installer.c:583, `sceBgftDownloadUnregisterTask`
- nexHEN @0b15de9: src/source/daemon/source/pkg_server.cpp:269 (paraphrase: its own in-process queue).
- nexHEN @0b15de9: src/source/daemon/source/pkg_server.cpp:475, `cancel_item`. A queue-level cancel.
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:875 (paraphrase: polls progress through the resolved BGFT backend).
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:656, `sceBgftServiceIntDownloadUnregisterTask`. An optional function resolved at run time.
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:574 (paraphrase: the system keeps its own download queue alongside nexHEN's).
- NOVA-HEN: source/common/jobs/jobs.cpp:56, `void JobContext::progress(double fraction, const std::string& phase)`
- NOVA-HEN: source/common/jobs/jobs.cpp:135, `CancelResult JobManager::cancel(const std::string& id)`
- NOVA-HEN: docs/ARCHITECTURE.md:99, "one JobManager worker thread"
- NOVA-HEN: docs/ARCHITECTURE.md:111, "jobs.json                unfinished jobs (recoverable kinds are re-queued)"
- nova-sdk: docs/PROTOCOL.md:321, "`jobs.cancel {job_id}` | `MANAGE_JOBS` | `jobs`"
- nova-sdk: docs/PROTOCOL.md:328-332, "`{job_id, kind, state: queued|running|completed|failed|cancelled, progress: 0..1,"

**Absence search.**
- **Link stubs.** Ran `nm -D --defined-only` on v0.9 libSceAppInstUtil.so, filtered with `Cancel|Pause|Resume|Abort|Stop|Suspend|Register|Start|Status|Progress|ByPackage`. The only cancels are AppCancelGetAllAppSize, AppCancelGetAppOtherSize, AppCancelMoveApps, AppCancelUnInstall, AppCancelableUnInstall(ByUser) and CancelDataDiscCopy. There is no CancelInstall, PauseInstall, ResumeInstall, InstallByPackage or GetInstallStatus; all of these exist in v0.50.
- **BGFT.** A byte-level search for `bgft` over all of v0.9 found nothing.
- **Headers and samples.** No install or queue declaration (same grep as for install).
- **Nearest existing.** The progress and status queries above, for watching; JobManager, for queueing and for cancelling items not yet handed over.

**Limitations.**
1. An install already handed to the system cannot be cancelled or paused through v0.9 public API; the BGFT route is C. Cancelling a running install job could only stop NOVA watching it, and must not be reported as "cancelled". The proposal is that `jobs.cancel` on such a job answers `CONFLICT`.
2. The progress functions are undeclared, and their structures are known from no in-scope source. Whether they track installs started with `sceAppInstUtilAppInstallPkg` (rather than BGFT tasks) is unknown.
3. JobManager has one worker thread, so polling must run in short steps.
4. After a NOVA restart, an install job cannot simply be re-run. It must re-attach by title or content id, or be marked failed.
5. Hand-offs are serialised, one at a time, as the references do it.

**Activator dependency.** The queue itself has none. Each hand-off inherits the install dependency: fPKG acceptance and process rights.

**Firmware.** v0.9 claims none. nexHEN treats BGFT pause, resume, stop and unregister as optional exports on PS4 (src/source/daemon/source/pkg_install.cpp:650-659). That suggests availability varies, but nexHEN names no firmware.

**How others do it.**
- **ps4_remote_pkg_installer.** Start, stop, pause, resume, unregister and progress over HTTP, all on BGFT tasks (src/installer.c:447, :481, :515, :549, :583, :666).
- **nexHEN.** Its own queue drives one BGFT task at a time (pkg_server.cpp:269, :386, :475; pkg_install.cpp:875).
- **GoldHEN.** No source.

**Verification.** Confirmed B. Corrections applied: the nova-sdk PROTOCOL.md lines for `jobs.cancel` and the job model were updated (now :321 and :328-332), and so were the `jobs.get`/`jobs.list` line (:320) and the job events line (:329-331).

#### installQueue, PS5: B

**Finding.**
- **The NOVA side is as on PS4.** The existing JobManager with `jobs.*` and `job.*` events.
- **System-side controls are exported.** Unlike v0.9, v0.50 stub-exports `sceAppInstUtilCancelInstall`, `sceAppInstUtilPauseInstall`, `sceAppInstUtilResumeInstall`, `sceAppInstUtilGetInstallStatus`, `sceAppInstUtilGetInstallProgress` and `sceAppInstUtilGetInstallProgressInfo`.
- **What NOVA could do.** Queue installs, watch each one and cancel an install in flight, all through stub exports.
- **Why B.** Three reasons:
  - Every prototype and the status structure are undeclared, and known only from GPL references.
  - nexHEN wraps cancel, pause and resume in the same credential change it uses for install.
  - nexHEN treats those exports as possibly missing at run time.

**Evidence.**
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:64 (nm), `sceAppInstUtilCancelInstall`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:98 (nm), `sceAppInstUtilPauseInstall`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:103 (nm), `sceAppInstUtilResumeInstall`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:82 (nm), `sceAppInstUtilGetInstallStatus`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:79 (nm), `sceAppInstUtilGetInstallProgress`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:80 (nm), `sceAppInstUtilGetInstallProgressInfo`
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:87 (nm), `sceAppInstUtilGetPatchInstallStatus`. Added by the verifier.
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:343 (nm), `sceSystemServiceAppGetAppInstallStatus`. A second status export, added by the verifier.
- etaHEN @dafa13b: src/Source Code/util/source/DirectPKGInstaller.cpp:111, `sceAppInstUtilGetInstallStatus`. Declared by etaHEN itself and keyed by content id; the status structure is etaHEN's own (:103).
- etaHEN @dafa13b: src/Source Code/util/source/DirectPKGInstaller.cpp:213 (paraphrase: polls until the title is playable).
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:92, `sceAppInstUtilCancelInstall_f`. nexHEN's own declaration.
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:135 (paraphrase: logs that an export is missing and falls back to queue-level control).
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:398, `AuthGuard`. Cancel runs under the credential change (call at :400), and so do pause (:410-412) and resume (:424-426).
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:418 (paraphrase: when pause is unavailable, it stops only its own queue while the console keeps downloading).
- nexHEN @0b15de9: src/source/daemon/source/pkg_install.cpp:250, `sceAppInstUtilGetInstallStatus_f`
- ProsperoMgr @231363b: src/source/helpers/prospero_pkgd.c:333, `sceAppInstUtilGetInstallStatus`
- ProsperoMgr @231363b: src/source/backend/src/pkg_installer.cpp:695 (paraphrase: cancels only its own download phase; no system cancel call anywhere in its tree).
- ProsperoMgr @231363b: src/README.md:282 (paraphrase: queued installs run one after another).
- NOVA-HEN: source/common/jobs/jobs.cpp:144, `if (j.state == JobState::Running) return CancelResult::CancelRequested;`
- NOVA-HEN: docs/ARCHITECTURE.md:99, "one JobManager worker thread"
- nova-sdk: docs/PROTOCOL.md:329-331, "Events `job.started`, `job.progress`, `job.completed`, `job.failed`, `job.cancelled` carry the job object"

**Absence search.**
- **Headers.** No declaration of any install, status or cancel function. Ran `grep -rniE 'appinst|install|bgft'` over target/include and include_common: no console-specific hit.
- **Samples.** Only install_app, which neither polls nor cancels.
- **Link stubs.** `nm` filtered with `Cancel|Pause|Resume|Status|Progress` returns rows 64, 79-82, 87, 98 and 103. No BGFT export.
- **References.** Ran `grep -rnE 'CancelInstall|PauseInstall|ResumeInstall'` over ProsperoMgr and etaHEN: no call. nexHEN is the only reference that calls them.

**Limitations.**
1. No SDK prototypes or structures. NOVA needs clean-room declarations.
2. The rights caveat is the same as for install.
3. The stub exporting a function does not guarantee that the console's library has it on every firmware. NOVA must degrade to "cancel only before hand-off" and report that limitation.
4. One JobManager worker, so polling must not monopolise it.
5. After a restart, jobs must re-attach by content id.
6. The system keeps its own install list. NOVA's queue must not claim installs it did not start.
7. Pause and resume would need new methods, and the ConsoleProvider interface does not ask for them (nova-sdk: docs/PROVIDER.md:44 lists only "List and cancel install tasks"). They are left out.

**Activator dependency.** The queue has none. Hand-off and system-side cancel inherit the install dependency.

**Firmware.** v0.50 claims none. ProsperoMgr's below-firmware-11 installer rule applies to the hand-off (see install, PS5). nexHEN resolves pause, resume and cancel as optional (pkg_install.cpp:135, :179-184), which suggests they are not present everywhere, but it names no firmware.

**How others do it.**
- **nexHEN.** Its own queue, with optional cancel, pause and resume called under a credential change.
- **etaHEN.** No queue; it polls status until the title is playable.
- **ProsperoMgr.** Its own sequential job queue. It cancels only before hand-off and polls status in its elevated helper.

**Verification.** Confirmed B. The verifier also confirmed that pause and resume run under nexHEN's credential change (:410-412, :424-426). The job-events line was corrected to nova-sdk PROTOCOL.md:329-331.

### 4.4 restMode

#### restMode, PS4: B

**Finding.**
- **What is exported.** The v0.9 link stubs export the shell-core power functions in libSceSystemService.so: `sceSystemStateMgrEnterStandby`, `sceSystemStateMgrGetCurrentState`, `sceSystemStateMgrIsStandbyModeEnabled`, and `sceShellCoreUtilEnterPowerLockSection` / `LeavePowerLockSection`. No header declares their prototypes.
- **Documentation.** The SDK's browser sample documents the pattern of declaring your own prototype for a SystemService stub, but not for these functions. No PS4 reference calls EnterStandby; nexHEN only polls GetCurrentState.
- **What NOVA could report.** It could request rest mode, and report a partial "can it rest": the rest-mode setting, the current state and NOVA's own jobs. It cannot see a system-wide download queue with the pinned stubs. Surviving rest is the activator's business.

**Evidence.**
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:360 (idx), `sceSystemStateMgrEnterStandby`
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:118 (idx), `sceSystemStateMgrGetCurrentState`
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:136 (idx), `sceSystemStateMgrIsStandbyModeEnabled`
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:445 (idx), `sceShellCoreUtilEnterPowerLockSection`. Leave is at :291 (idx). This is the nearest API for keeping the console awake while a NOVA job runs.
- ps4-payload-sdk v0.9: target/lib/libSceAppInstUtil.so:67 (idx), `sceAppInstUtilGetInstallProgress`. Per content only; it cannot list a system queue. Added by the verifier.
- ps4-payload-sdk v0.9: samples/browser/main.c:27, `int sceSystemServiceLaunchWebBrowser(const char *uri, void*);`. The SDK pattern of declaring your own prototype for a stubbed SystemService function.
- ps4-payload-sdk v0.9: samples/browser/Makefile:30, `-lSceSystemService -lSceUserService`
- nexHEN @0b15de9: src/source/daemon/source/rest.cpp:46, `rest_state`. Treats GetCurrentState values 300 and 500 as rest; this is the only source for those values.
- nexHEN @0b15de9: src/source/daemon/source/rest.cpp:209, `sceSystemStateMgrGetCurrentState`. Polled; nexHEN never calls EnterStandby.
- nexHEN @0b15de9: src/source/common/headers/sdk_defs.h:295, `sceSystemStateMgrGetCurrentState`. nexHEN declares the prototype itself.
- nexHEN @0b15de9: src/source/daemon/source/rest.cpp:49 (paraphrase: on PS4 the activator pauses its payload services across rest; NOVA is not on its list).
- nexHEN @0b15de9: src/source/daemon/source/rest.cpp:197 (paraphrase: activator-side state re-applied after wake; activator territory).
- GoldHEN public repo @3bb36e7: src/README.md:26 (paraphrase: lists rest-mode support). Also src/CHANGELOG.md:75 (paraphrase: rest-mode support improved in a later version).
- ProsperoMgr @231363b: src/source/backend/include/ps5_services.hpp:24, `sceSystemStateMgrEnterStandby`. Declared with one int parameter.
- etaHEN @dafa13b: src/Source Code/daemon/source/main.cpp:97, `sceSystemStateMgrEnterStandby`. Declared with no parameters. The two providers disagree, and the SDK declares no prototype.
- ps4_remote_pkg_installer @f128341: src/installer.c:666, `sceBgftDownloadGetProgress`. Only for its own tasks, and not in the pinned stubs.
- ps-payload-sdk source @b592afb: sce_stubs/ps4/libSceBgft.c:150, `sceBgftServiceIntDownloadFindActiveTask`. Context only: unpinned.
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:19 (idx), `sceShellCoreUtilShowErrorDialog`. The nearest dialog: an error display with no yes/no answer.
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:96, "power.write (rest mode, wake, reboot) | none: no v1 method"
- NOVA-HEN: source/platform/ps4/ps4_platform.cpp:159-160, `confirm_elevated_scopes` returns `ok(false)`

**Absence search.**
- **Headers.** Ran `grep -rn -E 'sceSystemStateMgr|sceShellCoreUtil|sceSystemService|sceLncUtil'` over v0.9 and v0.50 target/include: no declarations. The verifier ran `grep 'sce[A-Z][A-Za-z]+\s*\('` over both SDKs' headers: 0 hits.
- **Link stubs.**
  - Ran `nm -D --defined-only` over every target/lib/*.so of both SDKs, filtered with `bgft|DownloadGetProgress|DownloadTask|IsDownloading|GetTaskProgress`: 0 hits. There is no libSceBgft.so.
  - The verifier's wider pattern (`bgft|download|msgdialog|PlayGo|IsDownloading|StandbyMode|SystemStateMgr(Get|Is)`) also found no BGFT and no MsgDialog. It did find the per-content AppInstUtil progress exports above.
- **Samples.** Ran `grep -rn -i -E 'standby|SystemStateMgr|ShellCoreUtil|PowerLock|bgft'` over samples/ of both SDKs: 0 hits.
- **Nearest existing.** In libSceSystemService.so: GetCurrentState (:118), IsStandbyModeEnabled (:136), IsShellUIShutdownInProgress (:347), sceShellCoreUtilIsExternalStorageAppMoveInProgress (:372), and the PowerLock pair (:445, :291), all (idx). Also `sceKernelIsMainOnStandbyMode` in libkernel.so (:489 (idx)).

**Limitations.**
1. No prototype in any pinned header, and the providers disagree on the argument.
2. A system-wide download or install queue cannot be read with the pinned stubs, so "can it rest" is limited to the setting, the state, external-storage moves and NOVA's own jobs. NOVA must never guess "download running".
3. The meaning of the state values comes from one provider.
4. Whether shell-core accepts the request from the payload's process depends on the credentials the loader gave it.
5. After wake, NOVA's listening socket and Bridge sessions may be gone, and the activator decides what it revives.
6. If rest mode is disabled in the console's power settings, EnterStandby's behaviour is unknown.

**Activator dependency.** Yes. The activator decides the process's credentials (and so whether shell-core accepts the request), and whether homebrew state and NOVA survive rest and wake. NOVA must not re-apply activator state itself.

**Firmware.**
- **Pinned SDK.** v0.9 has no firmware claim.
- **Unpinned source.** ps-payload-sdk source @b592afb: crt/ps4/kernel_offsets.c:208 lists 1.05 to 14.02 as confirmed (paraphrase). Context only, and it covers kernel helpers NOVA does not use.
- **Provider claims.** nexHEN claims PS4 4.74 to 14.04 (src/README.md:68).
- No source gives firmware-specific state values or EnterStandby behaviour.

**How others do it.**
- **nexHEN.** Watches GetCurrentState, pauses its own services before rest, and re-applies activator state after wake. It never enters standby itself.
- **GoldHEN.** Lists rest-mode support as an activator feature.
- **ps4_remote_pkg_installer.** No power calls.

**Verification.** Confirmed B. Changes applied:
- **Line numbers.** COMPATIBILITY_MATRIX.md:92 became :96 and :99 became :103-104. PROTOCOL.md:117 became :163-165, and the method-table lines became :297-321.
- **Wording.** The verifier narrowed limitation 2 from "no install visibility" to "no system-wide queue visibility", because per-content progress queries are exported.

#### restMode, PS5: B

**Finding.**
- **What is exported.** The v0.50 stubs export EnterStandby, GetCurrentState, IsStandbyModeEnabled and the PowerLock pair. They also export a PS5-only `sceSystemStateMgrRequestToKeepMainOnStandby`, all in libSceSystemService.so. No header declares them.
- **References.** ProsperoMgr calls `sceSystemStateMgrEnterStandby(0)` through a direct link, 800 ms after replying, so its HTTP reply goes out first. nexHEN polls GetCurrentState and cleans up its sandboxes before rest.
- **Why B.** Requesting rest is reachable through public stubs. Reporting "can it rest" is partial.

**Evidence.**
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:45 (idx), `sceSystemStateMgrEnterStandby`
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:193 (idx), `sceSystemStateMgrGetCurrentState`
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:310 (idx), `sceSystemStateMgrIsStandbyModeEnabled`
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:223 (idx), `sceShellCoreUtilEnterPowerLockSection`. Leave is at :416 (idx).
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:139 (idx), `sceSystemStateMgrRequestToKeepMainOnStandby`. Semantics undocumented; do not rely on it.
- ps5-payload-sdk v0.50: target/lib/libkernel.so:513 (idx), `sceKernelIsMainOnStandbyMode`. Added by the verifier.
- ps5-payload-sdk v0.50: target/lib/libSceAppInstUtil.so:59 (idx), `sceAppInstUtilGetInstallStatus`. Per content only. Added by the verifier.
- ps5-payload-sdk v0.50: samples/browser/main.c:29, `int sceSystemServiceLaunchWebBrowser(const char *uri, void*);`
- ps5-payload-sdk v0.50: samples/browser/Makefile:30, `-lSceSystemService -lSceUserService`
- ProsperoMgr @231363b: src/source/backend/src/api_routes.cpp:440, `EnterStandby`. A wrapper that calls `sceSystemStateMgrEnterStandby` with 0.
- ProsperoMgr @231363b: src/source/backend/src/api_routes.cpp:449-454 (paraphrase: delayed 800 ms so the reply reaches the client before the console goes down).
- ProsperoMgr @231363b: src/source/backend/src/api_routes.cpp:484, `ConsoleBusy`. Covers only its own file and package jobs.
- ProsperoMgr @231363b: src/source/backend/include/ps5_services.hpp:24, `sceSystemStateMgrEnterStandby`. One int parameter.
- etaHEN @dafa13b: src/Source Code/daemon/source/main.cpp:97, `sceSystemStateMgrEnterStandby`. No parameters: the conflict again.
- nexHEN @0b15de9: src/source/daemon/source/rest.cpp:161, `sceSystemStateMgrGetCurrentState`. Rest detection.
- nexHEN @0b15de9: src/source/daemon/source/rest.cpp:180, `unmount_sandboxes`. PS5 clean-up before rest.
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:376 (idx), `sceSystemModalDialogOpen`. Undeclared, no sample.
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:96, "power.write (rest mode, wake, reboot) | none: no v1 method"
- NOVA-HEN: source/platform/ps5/ps5_platform.cpp:149-150, `confirm_elevated_scopes` returns `ok(false)`

**Absence search.**
- **Headers and samples.** The same patterns as for PS4, over the v0.50 headers and samples: no declarations, no sample use.
- **Link stubs.** No BGFT or download-task export, and no libSceBgft.so.
- **Unpinned sources.** Neither unpinned source has a PS5 BGFT stub. ps5-payload-sdk source @6dfb63e: crt/rtld_sprx.c:93 only names the module.
- **Dialogs.** No libSceMsgDialog.
- **Nearest existing.** In libSceSystemService.so: GetCurrentState (:193), IsStandbyModeEnabled (:310), IsShellUIShutdownInProgress (:95), IsExternalStorageAppMoveInProgress (:170) and the PowerLock pair, all (idx).

**Limitations.**
1. No declared prototype, and the providers conflict on the argument.
2. No system-wide queue visibility. "Can it rest" covers only the setting, the state and NOVA's own jobs.
3. The state values come from one provider.
4. Shell-core acceptance depends on the process's credentials.
5. Bridge connections drop when the console sleeps. The reply must go out first, as a job plus a short delay.
6. RequestToKeepMainOnStandby is undocumented.

**Activator dependency.** Yes: for the process's credentials, and for what happens to payloads across rest and wake.

**Firmware.**
- **Pinned SDK.** v0.50 has no firmware claim.
- **Unpinned source.** The ps-payload-sdk source's PS5 kernel table covers firmware from 1.00 to 14.23 (ps-payload-sdk source @b592afb: crt/ps5/kernel_offsets.c:31, :322, paraphrase). Context only.
- **Provider claims.** nexHEN claims PS5 "any with a kernel exploit" (src/README.md:69). ProsperoMgr states no range (src/README.md:91, paraphrase).
- No firmware-specific note on EnterStandby.

**How others do it.**
- **ProsperoMgr.** Enters rest from a background thread after a delay, and has an idle schedule based only on its own jobs (api_routes.cpp:440, :449-454, :484-487).
- **nexHEN.** Watches state and cleans up before rest.
- **etaHEN.** Declares EnterStandby in its daemon with no call there. Its only call is inside its activation bootstrapper, which is out of scope.

**Verification.** Confirmed B. The verifier made two refinements:
- **Queue visibility.** Per-content install status is exported, so the limitation reads "no system-wide queue visibility".
- **Dialog exports.** `sceSystemModalDialogOpen` and libSceImeDialog are exported, but they have no sample and no provider use, so they are listed as nearest-existing and not relied on.

COMPATIBILITY_MATRIX and PROTOCOL line numbers were corrected as for PS4.

### 4.5 klog

#### klog, PS4: B

**Finding.**
- **The SDK only writes.** v0.9 has no klog read API. ps4/klog.h only writes, through helpers defined in crt1.o.
- **Reading uses POSIX.** Reading the kernel log needs only declared, stub-exported POSIX calls (`open`, `read`, `poll`, `ioctl` with `FIONREAD`) on the standard FreeBSD `/dev/klog` device.
- **Competition.** PS4 activators already run a klog server on port 3232: GoldHEN, and nexHEN's bundled klogsrv, which is on by default. `/dev/klog` behaves as a single consuming stream, so a second reader in NOVA would either fail to open it or take lines away from the user's existing tools. Device visibility also depends on the process's jail and credentials.
- **Low-impact variant.** Read the activator's klog service as a TCP client on 127.0.0.1:3232.

**Evidence.**
- ps4-payload-sdk v0.9: target/include/ps4/klog.h:23, `int klog_printf(const char *fmt, ...);`. Also `klog_puts` (:24) and `klog_perror` (:25); write-only.
- ps4-payload-sdk v0.9: target/lib/crt1.o (nm), `T klog_printf`, `T klog_puts`, `T klog_perror`, `T __klog_init`. No read helper exists.
- ps-payload-sdk source @b592afb: crt/shared/klog.c:66 (paraphrase: klog_printf writes through a debug service call, not /dev/klog). Context only.
- ps4-payload-sdk v0.9: target/include/fcntl.h:307, `int open(const char *, int, ...);`
- ps4-payload-sdk v0.9: target/include/unistd.h:357, `ssize_t read(int, void *, size_t);`
- ps4-payload-sdk v0.9: target/include/sys/filio.h:46, `#define FIONREAD _IOR('f', 127, int)`. ioctl is declared at sys/ioccom.h:75 and poll at poll.h:99.
- ps4-payload-sdk v0.9: target/lib/libkernel.so:376 (idx), `open`. read is :280, poll :341, ioctl :568 (idx).
- ps4-payload-sdk v0.9: target/include/syslog.h:37, `#define _PATH_LOG "/user/homebrew/var/run/log"`. The homebrew syslog socket, not the kernel log.
- ps4-payload-sdk v0.9: target/include/sys/sysctl.h:802, `int sysctlbyname(const char *, void *, size_t *, const void *, size_t);`. Exported at libkernel.so:87 (idx). No source uses it for the kernel message buffer, so a backlog read is unverified. Added by the verifier.
- ps4-payload-sdk v0.9: target/lib/libkernel.so:465 (idx), `sceKernelEventLogRead`. An "event log", not klog. No prototype, sample or provider use. Added by the verifier.
- GoldHEN public repo @3bb36e7: src/README.md:37 (paraphrase: klog server on port 3232).
- GoldHEN public repo @3bb36e7: src/CHANGELOG.md:74 (paraphrase: klog server added in 2.1) and :64 (paraphrase: tty redirected into klog).
- nexHEN @0b15de9: src/source/bootstrapper/source/main.cpp:236 (paraphrase: bundles a prebuilt klogsrv for PS4).
- nexHEN @0b15de9: src/docs/configuration.md:71 (paraphrase: klogsrv enabled by default).
- nexHEN @0b15de9: src/source/common/headers/payload.h:47 (paraphrase: port 3232).
- nexHEN @0b15de9: src/source/daemon/source/rest.cpp:49 (paraphrase: klog readers paused across rest on PS4).
- nexHEN @0b15de9: src/tools/prerequisites.sh:70 (paraphrase: klogsrv is built from an external klog server project). ProsperoMgr @231363b: src/source/backend/include/config.hpp:31 (paraphrase) describes that project as a raw /dev/klog tail. Together they are indirect PS4 evidence that the device is readable from a payload.
- NOVA-HEN: source/platform/ps4/ps4_platform.cpp:151, "klog is commonly readable from the LAN."
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:98, "log.read: klog | none: no v1 method"
- nova-sdk: docs/PROTOCOL.md:316, "`diagnostics.getLogs {cursor?, limit?, level?}` | `READ_DIAGNOSTICS` | `diagnostics` | redacted". NOVA's own log, not the kernel log.

**Absence search.**
- **Patterns.** `klog_read|klog_open|readklog|"/dev/klog"|KERN_MSGBUF|kern\.msgbuf|_PATH_KLOG`, then the verifier's `dev/klog|kern\.msgbuf|KERN_MSGBUF|dmesg|klog_read|_PATH_KLOG`.
- **Scope.** Both pinned SDKs' headers and samples, and both unpinned source trees.
- **Result.** No /dev/klog anywhere in SDK material.
- **Link stubs.** Ran `nm -D` filtered with `klog|msgbuf|dmesg|syslog|LogText|GetLog|ReadLog|DebugOut|tty`. It found only write-side or unrelated symbols:
  - `syslog`, `vsyslog` and `sceLibcDebugOut`;
  - `sceKernelDebugOutText`;
  - the undocumented `sceKernelDebugGetPrivateLogText` and `sceKernelDebugGetSdkLogText` (libkernel_sys.so:360, :875 (idx)), with no prototype, sample or provider use;
  - the EventLogRead pair.
- **msgbuf.** sys/msgbuf.h declares kernel-side functions only (:70).
- **Nearest usable.** POSIX I/O on /dev/klog.

**Limitations.**
1. Single consuming stream. When another reader holds it, a second open may fail (stock FreeBSD behaviour) or the readers may split the lines (observed on PS5). On PS4 the activators' servers are usually already reading.
2. Device visibility depends on the process's jail and credentials.
3. Probably only output since open is available, with no backlog guarantee.
4. The content is system-wide: other payloads' output, paths, addresses. It must not reach tv clients by default.
5. Across PS4 rest, nexHEN pauses klog readers.
6. The relay alternative depends on the activator's service being enabled.

**Activator dependency.** Yes. The activator decides whether /dev/klog is reachable, whether its own server already consumes the stream, and what is written there.

**Firmware.** No claim in the pinned SDK. GoldHEN's klog server dates from 2.1. nexHEN claims PS4 4.74 to 14.04. No firmware-specific /dev/klog note.

**How others do it.**
- **GoldHEN.** A closed binary that serves 3232.
- **nexHEN.** Bundles klogsrv on 3232, on by default, and pauses it across rest.
- No PS4 source in the set opens /dev/klog directly.

**Verification.** Confirmed B. Corrections applied:
- COMPATIBILITY_MATRIX.md:94 became :98.
- PROTOCOL.md:235 became :316 (diagnostics.getLogs) and :115 became :161 (tv default).
- The verifier added the EventLogRead and sysctlbyname items, and the klogsrv provenance.

#### klog, PS5: B

**Finding.**
- **As on PS4.** v0.50 only writes (ps5/klog.h). Reading uses declared, stub-exported POSIX I/O on /dev/klog.
- **Direct readers exist.** Two PS5 providers read the device: etaHEN's klog server streams it on port 9081, and ProsperoMgr opens it to watch for a line.
- **Relay.** ProsperoMgr otherwise tails the bundled klogsrv on 127.0.0.1:3232 as a TCP client, and notes that concurrent readers split the lines.
- **Why B.** Limited by contention for the single stream, by the process's jail and credentials, and by the sensitivity of the content.

**Evidence.**
- ps5-payload-sdk v0.50: target/include/ps5/klog.h:23, `int klog_printf(const char *fmt, ...);`. Write-only (:24, :25).
- ps5-payload-sdk v0.50: target/lib/crt1.o (nm), `T klog_printf`, `T klog_puts`, `T klog_perror`, `T __klog_init`
- ps5-payload-sdk v0.50: target/include/fcntl.h:318, `int open(const char *, int, ...);`
- ps5-payload-sdk v0.50: target/include/unistd.h:357, `ssize_t read(int, void *, size_t);`
- ps5-payload-sdk v0.50: target/include/sys/filio.h:46, `#define FIONREAD _IOR('f', 127, int)`. ioctl is at sys/ioccom.h:79 and poll at poll.h:112.
- ps5-payload-sdk v0.50: target/lib/libkernel.so:471 (idx), `open`. read is :398, poll :1071, ioctl :1120 (idx).
- ps5-payload-sdk v0.50: target/include/sys/sysctl.h:1076, `int sysctlbyname(const char *, void *, size_t *, const void *, size_t);`. Exported at libkernel.so:170 (idx). Unused for the kernel message buffer by any source, so a backlog stays an open question.
- ps5-payload-sdk v0.50: target/lib/libkernel.so:202 (idx), `sceKernelEventLogRead`. Undocumented, and not klog.
- etaHEN @dafa13b: src/Source Code/util/source/klog.c:59 (paraphrase: opens the kernel log device non-blocking).
- etaHEN @dafa13b: src/Source Code/util/source/klog.c:44, `klog_get_available_size`. Sizes reads with FIONREAD (:46).
- etaHEN @dafa13b: src/Source Code/util/source/klog.c:179 (paraphrase: does not start its server on test kits).
- etaHEN @dafa13b: src/README.md:92 (paraphrase: port 9081) and :123 (paraphrase: klog setting off by default).
- ProsperoMgr @231363b: src/source/backend/src/autoloader.cpp:40 (paraphrase: opens /dev/klog read-only non-blocking; logs the failure at :41).
- ProsperoMgr @231363b: src/source/backend/src/autoloader.cpp:55 (paraphrase: klogsrv may be reading too and then gets some of the lines).
- ProsperoMgr @231363b: src/source/backend/include/config.hpp:34, `kKlogsrvPort`. Port 3232; the relay client is at src/source/backend/src/klog_client.cpp:47.
- ProsperoMgr @231363b: src/source/backend/src/log.cpp:39 (paraphrase: payload output lands in the kernel log). So the stream carries other payloads' logs.
- ProsperoMgr @231363b: src/source/backend/src/api_routes.cpp:676 (paraphrase: relays klogsrv lines to its own clients).
- nexHEN @0b15de9: src/source/bootstrapper/source/main.cpp:578 (paraphrase: bundles klogsrv on PS5); on by default (src/docs/configuration.md:71).
- NOVA-HEN: source/platform/ps5/ps5_platform.cpp:141, "klog is commonly readable from the LAN."
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:98, "log.read: klog | none: no v1 method"

**Absence search.** As for PS4, over the PS5 headers, samples and stubs and both unpinned trees: no /dev/klog in SDK material. The undocumented `sceKernelDebugGetPrivateLogText` and `sceKernelDebugGetSdkLogText` are at libkernel_sys.so:806, :975 (idx), with no use anywhere. Nearest usable: POSIX I/O on /dev/klog.

**Limitations.**
1. Single consuming stream. Readers split lines or the open fails, and nexHEN's and ProsperoMgr's klogsrv and etaHEN's optional server compete with NOVA.
2. Device access depends on the process's jail and credentials.
3. Probably no backlog.
4. The content is system-wide and sensitive.
5. Behaviour may differ on test kits (etaHEN skips them).
6. The relay depends on the activator's service being enabled.

**Activator dependency.** Yes, as on PS4.

**Firmware.** No claim in the pinned SDK. nexHEN claims "any with a kernel exploit". etaHEN gives no range for its klog server. No firmware-specific note.

**How others do it.**
- **etaHEN.** Reads the device and streams it over TCP 9081; off by default and not on test kits.
- **ProsperoMgr.** Opens the device for one watcher, and otherwise relays 127.0.0.1:3232.
- **nexHEN.** Bundles klogsrv.

**Verification.** Confirmed B. Line corrections as for PS4. The verifier added the EventLogRead, sysctlbyname and relay items.

### 4.6 saves

On both consoles the class is **B for the documented part and out for the key-bound part**:

- **Documented part.** Listing the foreground user's save containers, and copying them byte for byte, still encrypted, to an allow-listed root and back. Same user, same console.
- **Key-bound part.** Mounting, decrypting, editing, re-signing, or moving saves to another account or console.

The ConsoleProvider contract asks for more than the documented part: it lists `listSaveFiles`, `readSaveFile` and `writeSaveFile` inside a save (nova-sdk: docs/PROVIDER.md:49). NOVA cannot offer those (see §7).

#### saves, PS4: B (opaque containers); contents out

**Finding.**
- **No save API in the SDK.** v0.9 declares no save-data function and ships no libSceSaveData stub.
- **What NOVA could do.** With POSIX calls declared in the headers, plus stub-exported user lookups, NOVA could list the foreground user's save containers in the on-disk layout one reference uses. It could copy each container (the image plus its sealed-key file) to an allow-listed root, and later put an unchanged copy back.
- **Caveats.** This is POSIX access over an undocumented layout, not a documented save API. And no source in the set shows that layout on a PS4 console: ProsperoMgr shows the PS4 layout only as backward-compatible saves on a PS5.
- **Mounting.** The stub exports `sceFsMountSaveData`, but no parameter or option layout exists in the SDK, its samples or any reference, and the one reference says mounting needs a privileged flow it does not have.
- **The app-level library.** The libSceSaveData functions are not stubbed in v0.9; resolving them would be private API (C).

**Evidence.**
- ps4-payload-sdk v0.9: target/lib/libSceFsInternalForVsh.so:107 (idx), `sceFsMountSaveData`. Public by export only.
- ps4-payload-sdk v0.9: target/lib/libSceFsInternalForVsh.so:73 (idx), `sceFsInitMountSaveDataOpt`. Its option structure is declared nowhere.
- ps4-payload-sdk v0.9: target/lib/libSceFsInternalForVsh.so:111 (idx), `sceFsUmountSaveData`
- ps4-payload-sdk v0.9: target/lib/libSceUserService.so:368 (idx), `sceUserServiceGetForegroundUser`
- ps4-payload-sdk v0.9: target/lib/libSceUserService.so:127 (idx), `sceUserServiceGetLoginUserIdList`
- ps4-payload-sdk v0.9: samples/browser/main.c:24, `int sceUserServiceInitialize(void*);`. The sample pattern for self-declaring UserService prototypes.
- ps4-payload-sdk v0.9: target/include/dirent.h:100, `DIR *opendir(const char *);`
- ps4-payload-sdk v0.9: target/include/fcntl.h:307, `int open(const char *, int, ...);`
- ps4-payload-sdk v0.9: target/lib/libkernel.so:660 (idx), `sceKernelGetAppInfo`
- ps4-payload-sdk v0.9: samples/ps/main.c:36, `int sceKernelGetAppInfo(pid_t pid, app_info_t *info);`. The sample's `app_info_t` carries `title_id` (:31). So "refuse restore while the title runs" has a sample-documented PS4 route: the process list plus this call. Corrected by the verifier.
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:276 (idx), `sceSystemServiceGetAppIdOfBigApp`. Also :125 (idx) `sceLncUtilGetAppIdOfBigApp` and :96 (idx) `sceLncUtilGetAppTitleId`; the verifier added those two.
- ps4-payload-sdk v0.9: samples/hello_dlfcn/main.c:57, `dlsym(libSceRandom, "sceRandomGetRandomNumber")`. dlopen/dlsym is documented for this function only.
- ps4-payload-sdk v0.9: target/include/ps4/kernel.h:141, `int32_t kernel_set_proc_rootdir(pid_t pid, intptr_t vnode);`. Declared, and excluded by NOVA's threat model.
- ProsperoMgr @231363b: src/source/backend/include/savedata.hpp:3 (paraphrase: copies opaque bytes; never mounts or decrypts, which needs a privileged flow it does not have).
- ProsperoMgr @231363b: src/source/backend/src/savedata.cpp:129, `ScanPs4Saves`. Pairs each image with its sealed-key file (:165).
- ProsperoMgr @231363b: src/source/backend/src/savedata.cpp:917, `PlanHasEveryKey`. Refuses a backup whose image lacks its key.
- ProsperoMgr @231363b: src/source/backend/src/savedata.cpp:925, `RestoreSaveBackup`. Refuses while the title runs (:992, `GetRunningTitleId`).
- ProsperoMgr @231363b: src/source/backend/src/savedata.cpp:267 (paraphrase: metadata comes from a sibling `savedata_meta` tree, parsed as a plain PSF).
- ProsperoMgr @231363b: src/source/backend/src/savedata.cpp:72, `ReadSaveDatabaseTitle`. The console also keeps a save database that a raw restore does not update.
- ProsperoMgr @231363b: src/source/backend/src/jailbreak.cpp:21, `EscalatePrivileges`. It widens its own rights before touching /user/home; NOVA does not.
- ps-payload-sdk source @b592afb: sce_stubs/ps4/libSceSaveData.c:254, `sceSaveDataMount`. Also :118, `sceSaveDataDirNameSearch`. Context only: unpinned, and no header declares them.
- nexHEN @0b15de9: src/source/shellui/mono/source/hooks.cpp:325, `AddDebugSavedataManagement`. A ShellUI hook; activator territory.
- etaHEN @dafa13b: src/Source Code/extern/pfd_sfo_tools/README.md:1 (paraphrase: vendored PS3 save tools). Key-bound and unused elsewhere. Added by the verifier.
- ps4-payload-sdk v0.9: target/lib/libSceSysCore.so:23 (idx), `sceApplicationSpawnCommonDialog`. Undocumented; not a confirmation path.
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:99, "saves.read / saves.write | none: no v1 method"
- NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:12-13, "sandbox escape, DRM or licence bypass, key extraction"
- NOVA-HEN: docs/ARCHITECTURE.md:105, "All writes stay inside the NOVA data directory"
- nova-sdk: docs/PROTOCOL.md:23, "Binary/media data never goes through"

**Absence search.**
- **Headers and samples.**
  - Ran `grep -rniE 'savedata|SaveData|save_data|sceSaveData|SceSaveData'` over target/include and samples of both pinned SDKs. Only unrelated FreeBSD hits: target/include/ufs/ffs/softdep.h:434 and target/include/cam/scsi/scsi_message.h:10.
  - The verifier ran `grep -rhoE 'sce[A-Z][A-Za-z0-9_]+'` over both SDKs' headers: 0 identifiers.
  - The verifier also ran `savedata|sdimg|sealed|sce_sys|param\.sfo|pfs`: FreeBSD noise only.
- **Link stubs.**
  - `ls target/lib | grep -i save`: no file. `strings` for `libSceSaveData`: nothing. `nm` for `sceSaveData`: nothing.
  - `readelf` filtered with `savedata` lists only the libSceFsInternalForVsh exports (mount, unmount, create image, allocate), some UserService settings, one AppInstUtil upload-status setter and one libkernel repair-token getter.
- **References.** Ran `grep 'sceFsMountSaveData|sceFsInitMountSaveDataOpt|sceSaveDataMount|sceSaveDataDirNameSearch|sealed_key|SealedKey|DecryptSealedKey|pfsmgr|sbl_srv'` over all references and secondary trees, excluding stubs. Only ProsperoMgr's sealed-key flag matches (savedata.hpp:29).
- **Layout.** Ran `grep '/user/home|savedata_prospero|sdimg_'` over all references except ProsperoMgr: only /user/homebrew paths. No PS4-console source of the layout exists in the set.
- **Nearest existing.** The `sceFsMountSaveData` stub, plus POSIX opendir and readdir (dirent.h:100, :103).

**Limitations.**
1. No save list or mount API, so listing depends on an undocumented layout that no in-scope source confirms on a PS4 console.
2. Opaque, still-encrypted containers only. No view of the files inside a save.
3. A restore may only put back an unchanged copy, for the same user on the same console, with image and sealed key together.
4. The POSIX route can reach every visible user's and title's containers, so NOVA itself must restrict access to the foreground user's saves.
5. Whether /user/home is visible and writable depends on the root view and uid the activator gives the payload.
6. A raw restore does not update the system save database, so whether the console stays consistent afterwards is unknown.
7. Writing outside /data/nova contradicts NOVA-HEN: docs/ARCHITECTURE.md:105, so a policy change is needed.
8. The Bridge carries no binary data and refuses messages over 256 KiB (nova-sdk: docs/PROTOCOL.md:23, :38). Backups must be jobs that copy to an allow-listed root on the console.

**Activator dependency.** Yes. Root view, uid and credentials come from the loader. If /user/home is not exposed, the capability reports `CAPABILITY_UNAVAILABLE`.

**Firmware.**
- **Pinned SDK.** v0.9 has no firmware list.
- **Context.** ps-payload-sdk source @b592afb: crt/ps4/kernel_offsets.c:208 lists 1.05 to 14.02 as confirmed (paraphrase).
- **Provider claims.** nexHEN claims 4.74 to 14.04. GoldHEN ships binaries named for 5.05, 6.72 and 9.00.
- No firmware-specific save note.

**How others do it.**
- **ProsperoMgr.** A PS5 payload that covers backward-compatible PS4 saves. It walks /user/home, pairs images with keys, backs up to USB, refuses restore while the title runs, and never mounts. It widens its own rights first.
- **nexHEN.** Adds the system's debug save menu through a ShellUI hook.
- **etaHEN.** Only names the save module in a table.
- **GoldHEN and ps4_remote_pkg_installer.** No save API.

**Verification.** Confirmed B. Corrections applied:
- **Running-title detection.** The claim that "no PS4 header or sample gives the prototype of sceKernelGetAppInfo" was marked DOES-NOT-SUPPORT and is dropped: samples/ps/main.c:36 declares it. The exported LncUtil big-app and title-id lookups were also added.
- **Line numbers.** PROTOCOL.md lines were updated: binary data :23, 256 KiB :38, scopes :156-158, never-default :163-165.
- **Mount nuance.** Mounting is blocked because no parameter layout exists and the only reference says it needs a privileged flow. Console keys alone are not the reason, since the system would handle the sealed key. Using the export would mean reverse-engineered parameters, which is the maintainer's call, and this study recommends against it. Decrypting outside the system, editing, re-signing and cross-account or cross-console moves stay C.

#### saves, PS5: B (opaque containers); contents out

**Finding.**
- **No save API in the SDK.** v0.50 declares no save-data function and ships no libSceSaveData stub.
- **What NOVA could do.** List, with declared POSIX calls, both trees ProsperoMgr uses: PS5-native images under `savedata_prospero`, and backward-compatible PS4 images with sealed keys under `savedata`. Read the plain metadata files the console keeps in a sibling `*_meta` tree. Find users and the running title through stub-exported lookups whose prototypes ProsperoMgr declares itself. Copy still-encrypted containers byte for byte to an allow-listed root, and put back an unchanged copy for the same user on the same console.
- **Mounting.** The PS5 stubs export more save functions than PS4 (`sceFsTransactionSaveDataMount`, `sceFsTransactionSaveDataReadParam`, `sceFsMountSaveData`). None has a prototype or documented parameters anywhere, and ProsperoMgr deliberately never mounts.

**Evidence.**
- ps5-payload-sdk v0.50: target/lib/libSceFsInternalForVsh.so:82 (idx), `sceFsMountSaveData`
- ps5-payload-sdk v0.50: target/lib/libSceFsInternalForVsh.so:194 (idx), `sceFsInitMountSaveDataOpt`
- ps5-payload-sdk v0.50: target/lib/libSceFsInternalForVsh.so:28 (idx), `sceFsTransactionSaveDataMount`
- ps5-payload-sdk v0.50: target/lib/libSceFsInternalForVsh.so:128 (idx), `sceFsTransactionSaveDataReadParam`. Signature and key needs undocumented.
- ps5-payload-sdk v0.50: target/lib/libSceUserService.so:241 (idx), `sceUserServiceGetForegroundUser`. Also :252 (idx) `sceUserServiceGetLoginUserIdList` and :428 (idx) `sceUserServiceGetPlayingBigAppTitleId`.
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:336 (idx), `sceSystemServiceGetAppIdOfRunningBigApp`. Also :509 (idx) `sceSystemServiceGetAppTitleId`.
- ps5-payload-sdk v0.50: target/include/dirent.h:95, `DIR *opendir(const char *);`
- ps5-payload-sdk v0.50: samples/test_privileges/main.c:57, `int sceKernelGetAppInfo(pid_t pid, app_info_t *info);`. Also declared at samples/ps/main.c:38.
- ps5-payload-sdk v0.50: samples/list_files/main.c:73, `kernel_set_proc_rootdir(pid, kernel_get_root_vnode());`. The SDK's own sample changes its root view before listing "/" and restores it at :75. A payload's default view may therefore not include /user/home.
- ps5-payload-sdk v0.50: samples/hello_dlfcn/main.c:58, `dlsym(libSceRandom, "sceRandomGetRandomNumber")`
- ProsperoMgr @231363b: src/source/backend/src/savedata.cpp:104, `ScanPs5Saves`. Also :280, `ListSaves`.
- ProsperoMgr @231363b: src/source/backend/src/savedata.cpp:259, `AttachSaveMetadata`. It reads the metadata from a sibling tree (:264, paraphrase: `savedata_prospero_meta` and `savedata_meta`), not from beside the image.
- ProsperoMgr @231363b: src/source/backend/src/savedata.cpp:72, `ReadSaveDatabaseTitle`
- ProsperoMgr @231363b: src/source/backend/src/savedata.cpp:906, `PlanHasEveryKey`. A PS4 image without its key is rejected.
- ProsperoMgr @231363b: src/source/backend/src/titles.cpp:837, `GetRunningTitleId`. Built on the two exported system-service lookups, with prototypes declared by ProsperoMgr (src/source/backend/include/ps5_services.hpp:15, `sceSystemServiceGetAppIdOfRunningBigApp`).
- ProsperoMgr @231363b: src/source/backend/src/jailbreak.cpp:21, `EscalatePrivileges`. It also sets uid 0 (:30, paraphrase).
- ProsperoMgr @231363b: src/source/backend/src/savedata.cpp:412, `kUsbMounts`. Backups go to USB roots.
- ps-payload-sdk source @b592afb: sce_stubs/ps5/libSceSaveData.c:290, `sceSaveDataMount`. Also :138, `sceSaveDataDirNameSearch`. Context only.
- nexHEN @0b15de9: src/source/shellui/mono/source/hooks.cpp:325, `AddDebugSavedataManagement`
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:376 (idx), `sceSystemModalDialogOpen`. Undocumented. Also samples/notify_debug/main.c:27, a one-way notice that can notify but cannot approve.
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:99, "saves.read / saves.write | none: no v1 method"
- NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:16, "has whatever rights the activator gives payloads"
- nova-sdk: docs/PROTOCOL.md:38, "more than 256 KiB is refused by the WebSocket layer"

**Absence search.**
- **Headers and samples.** The same greps as for PS4. Headers: only unrelated FreeBSD hits (softdep.h:469, scsi_message.h:10), and 0 `sce*` identifiers. Samples: only the install_app Makefile's sce_sys paths, which concern app install.
- **Link stubs.** No save-named library, no `libSceSaveData` string and no `sceSaveData` symbol. `readelf` filtered with `savedata` gives 16 libSceFsInternalForVsh exports plus some UserService, AppInstUtil and libkernel items.
- **References.** No provider or secondary tree declares parameters for any `sceFs*SaveData*` function.
- **Nearest existing.** The mount stub plus POSIX opendir and readdir (dirent.h:95, :98).

**Limitations.**
1. Listing depends on the layout ProsperoMgr observed, which neither Sony nor the SDK documents.
2. Opaque containers only. The plain metadata (title, subtitle, detail) can be shown if readable, but readability under NOVA's own uid is unknown, because ProsperoMgr reads it after escalating.
3. Same user and same console only. Restoring onto another account is key-bound.
4. The root view may not include /user/home or /system_data, and permissions under NOVA's uid are unknown.
5. A raw copy does not update the save database.
6. Writes into /user/home contradict NOVA's storage rule.
7. No bytes over the Bridge.

**Activator dependency.** Yes, as on PS4. The SDK's own sample shows that a payload may have to change its root view to see "/", and NOVA will not do that (NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:12-13).

**Firmware.** v0.50 has no firmware list. ps5-payload-sdk source @6dfb63e: crt/kernel.c:301-302 and :571 cover firmware from 1.00 to 14.23 (paraphrase; context only). nexHEN claims "any with a kernel exploit". No firmware-specific save note.

**How others do it.**
- **ProsperoMgr.** Lists with POSIX calls, reads metadata and the save database, backs up to USB, refuses restore while the title runs, never mounts or decrypts, and escalates first.
- **nexHEN.** Uses the ShellUI debug menu.
- **etaHEN.** No save code.

**Verification.** Confirmed B. Corrections applied:
- **Metadata location.** "Metadata param.sfo kept beside the image" was marked DOES-NOT-SUPPORT and is replaced: the files sit in a sibling `*_meta` tree (savedata.cpp:264).
- **Line numbers.** jailbreak.cpp:38 became :21 (EscalatePrivileges), and the PROTOCOL.md lines were updated.
- **Dialogs.** "v0.50 stubs only libSceNotification and libSceImeDialog" was incomplete: sceSystemModalDialogOpen and ShowErrorDialog are also exported. None is a documented yes/no prompt, so the conclusion (no approval path today) holds.
- **Mount nuance.** Same as for PS4.

### 4.7 files

#### files, PS4: B

**Finding.**
- **The SDK supports it fully.** v0.9 declares in headers and exports from stubs every call needed, including the `O_NOFOLLOW` flag. On PS4, `openat` and `fstatat` come only from libkernel_sys.so, which the SDK's mntinfo sample links.
- **NOVA has the resolver already.** Every storage path goes through allow-listed roots (`StorageService::resolve`), today with one root, /data/nova. Adding roots is ordinary code plus a protocol method.
- **Why B and not A.** Three reasons:
  - The activator's payload environment, not the SDK, decides which paths a payload can see and write, and NOVA does not widen that.
  - The protocol forbids binary data on the Bridge and caps messages at 256 KiB.
  - NOVA's containment check is lexical, so symlinks must be refused with realpath and O_NOFOLLOW.

**Evidence.**
- ps4-payload-sdk v0.9: target/include/dirent.h:100, `DIR *opendir(const char *);`. readdir is at :103.
- ps4-payload-sdk v0.9: target/include/fcntl.h:307, `int open(const char *, int, ...);`
- ps4-payload-sdk v0.9: target/include/fcntl.h:100, `#define O_NOFOLLOW 0x0100`
- ps4-payload-sdk v0.9: target/include/fcntl.h:311, `int openat(int, const char *, int, ...);`
- ps4-payload-sdk v0.9: target/include/stdlib.h:171, `char *realpath(const char * __restrict, char * __restrict);`
- ps4-payload-sdk v0.9: target/include/sys/mount.h:956, `int getmntinfo(struct statfs **, int);`. statfs is at :960.
- ps4-payload-sdk v0.9: target/lib/libSceLibcInternal.so:1974 (idx), `opendir`. realpath is :1397 (idx).
- ps4-payload-sdk v0.9: target/lib/libkernel.so:376 (idx), `open`. Also mkdir :604, rename :527, unlink :919, lstat :870 and fsync :1021 (idx).
- ps4-payload-sdk v0.9: target/lib/libkernel_sys.so:1123 (idx), `openat`. fstatat is :1081 (idx). Only libkernel_sys exports them on PS4.
- ps4-payload-sdk v0.9: samples/mntinfo/main.c:32, `getmntinfo(&buf, MNT_WAIT)`
- ps4-payload-sdk v0.9: samples/mntinfo/Makefile:28, `-lkernel_sys`. The sample documents linking the stub that has openat. Added by the verifier.
- ps4-payload-sdk v0.9: target/include/ps4/kernel.h:141, `int32_t kernel_set_proc_rootdir(pid_t pid, intptr_t vnode);`. Declared, and forbidden by NOVA's threat model.
- ps-payload-sdk source @b592afb: samples/shared/list_files/main.c:81 (paraphrase: the PS4 branch changes the root view before listing "/"). Context only.
- NOVA-HEN: source/services/storage/storage.cpp:10, `Outcome<std::string> StorageService::resolve(const std::string& root_id, const std::string& relative, bool for_write) const`
- NOVA-HEN: source/common/core/fs.cpp:181, `bool is_within(const std::string& root, const std::string& path)`. Lexical; does not resolve symlinks.
- NOVA-HEN: source/common/core/fs.cpp:173, `bool is_safe_relative_path(const std::string& rel)`
- NOVA-HEN: include/nova_hen/platform/interfaces.hpp:64, `struct StorageRoot`
- NOVA-HEN: source/platform/ps4/ps4_platform.cpp:97, `supported({"NOVA data directory only"})`
- NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:23, "Device secrets | `devices.json` (0600)". /data/nova holds device secrets.
- NOVA-HEN: docs/ARCHITECTURE.md:106, "NOVA never touches the activator's or other payloads' files."
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:100, "files.read / files.write (allowlist) | none: no v1 method"
- nova-sdk: docs/PROTOCOL.md:323, "There is no shell, memory, process-control or arbitrary-path method"
- nova-sdk: docs/PROTOCOL.md:23, "Binary/media data never goes through"
- nova-sdk: docs/PROTOCOL.md:353, "`storage.changed` `{}`: NOVA's storage changed; re-read what you show." This event concerns NOVA's own storage, not USB drives.
- GoldHEN public repo @3bb36e7: src/README.md:35 (paraphrase: FTP server on 2121). src/CHEATMENU.md:23 (paraphrase: GoldHEN keeps files under /user/data/GoldHEN).
- nexHEN @0b15de9: src/docs/configuration.md:54 (paraphrase: drive roots /mnt/usb0-7 and /mnt/ext0-7). Code-level list at src/source/daemon/headers/mounts.h:24.
- ps4_remote_pkg_installer @f128341: src/README:14 (paraphrase: needed activator-side /data mount patches). src/server.c:1520, `sceKernelOpen`; :1529, `sceKernelGetdents`. Both are exported by v0.9 (libkernel.so:761, :164 (idx)).
- ProsperoMgr @231363b: src/source/backend/src/file_manager.cpp:26, `KernelUnsafe`. Refuses /dev, /proc, /sys and /kern. Also :61, `ProtectedRoot`.

**Absence search.**
- **Protocol.** Ran `grep -niE 'files?|storage|save|path'` over §6 of nova-sdk docs/PROTOCOL.md (:297-325). The only hits are profiles rows and the no-arbitrary-path line (:323). Ran `grep 'files\.|saves?\.|READ_FILES|WRITE_FILES'` over PROTOCOL.md and the NOVA docs: only NOVA-HEN COMPATIBILITY_MATRIX.md:99-100. No files method exists.
- **openat.** Ran `readelf --dyn-syms -W` over every PS4 .so and `nm` over every .a: openat and fstatat are only in libkernel_sys.so.
- **Dialogs.** No Dialog or Notification library file in PS4 target/lib. The symbol-level dialog-like exports (sceApplicationSpawnCommonDialog, sceShellCoreUtilShowErrorDialog) are undocumented and are not confirmation paths.

**Limitations.**
1. Reach is set by the activator. NOVA must probe each root at start and mark missing ones `available:false`.
2. No source says whether /user/data and /data are the same storage on PS4.
3. USB drives appear at /mnt/usb0-7 and /mnt/ext0-7. Consoles have no USB change event, so NOVA must poll getmntinfo.
4. Mandatory exclusions: /data/nova (device secrets); the activators' folders; /dev, /proc, /sys and /kern (ProsperoMgr records that walking them panics a PS5, and this is unknown for PS4).
5. Symlinks: check realpath against the root and open with O_NOFOLLOW.
6. Transport: no binary data and a 256 KiB cap.
7. USB filesystem semantics (atomic rename, permissions) are unverified.

**Activator dependency.** Yes, for reach. GoldHEN's loader is on 9090 (src/README.md:36, paraphrase); nexHEN's ELF loader is on 9021 (src/README.md:152, paraphrase). NOVA already assumes /data/nova is reachable (NOVA-HEN: source/platform/ps4/main.cpp:23, `ro.data_dir = "/data/nova";`), which is unverified.

**Firmware.** No list in v0.9. No source gives a firmware-specific path or permission difference.

**How others do it.**
- **GoldHEN and nexHEN.** Whole-filesystem FTP, with no allowlist visible.
- **ps4_remote_pkg_installer.** Lists /data with sceKernel calls.
- **ProsperoMgr (PS5).** A denylist of kernel trees and protected mount roots, but otherwise arbitrary absolute paths, which NOVA must not copy.

**Verification.** Confirmed B. Changes applied:
- **storage.changed.** The input called it "an event for USB changes", and that was marked DOES-NOT-SUPPORT. It is dropped: the event means NOVA's own storage changed (nova-sdk: docs/PROTOCOL.md:353), so a USB hot-plug signal needs a new event.
- **nexHEN loader line.** Corrected to src/README.md:152.
- **Protocol line numbers.** Updated (:323, :23, :297-321, :163-165).

#### files, PS5: B

**Finding.**
- **The SDK supports it fully.** v0.50 declares and exports every call needed (openat and fstatat come from libc.a), and the SDK's samples use opendir, readdir and getmntinfo.
- **NOVA side.** As on PS4.
- **Why B.** Three reasons:
  - The SDK's own list_files sample changes the payload's root view before listing "/", so what a payload sees by default depends on the loader.
  - The protocol forbids binary data on the Bridge.
  - Symlinks must be refused.

**Evidence.**
- ps5-payload-sdk v0.50: target/include/dirent.h:95, `DIR *opendir(const char *);`
- ps5-payload-sdk v0.50: target/include/fcntl.h:318, `int open(const char *, int, ...);`. Also :325 `openat` and :100 `O_NOFOLLOW`.
- ps5-payload-sdk v0.50: target/include/stdlib.h:171, `char *realpath(const char * __restrict, char * __restrict);`
- ps5-payload-sdk v0.50: target/include/sys/mount.h:943, `int getmntinfo(struct statfs **, int);`. statfs is at :947.
- ps5-payload-sdk v0.50: target/lib/libSceLibcInternal.so:1098 (idx), `opendir`. readdir is :940 and realpath :274 (idx).
- ps5-payload-sdk v0.50: target/lib/libkernel.so:471 (idx), `open`. Also mkdir :588, rename :962, unlink :702, fsync :475, lstat :534 and stat :543 (idx).
- ps5-payload-sdk v0.50: target/lib/libc.a (nm), `T openat`, `T fstatat`
- ps5-payload-sdk v0.50: samples/list_files/main.c:37, `opendir(base_path)`. At :73 it calls `kernel_set_proc_rootdir(pid, kernel_get_root_vnode());`, and it restores the view at :75.
- ps5-payload-sdk v0.50: samples/mntinfo/main.c:32, `getmntinfo(&buf, MNT_WAIT)`
- ps5-payload-sdk v0.50: target/include/ps5/kernel.h:131, `int32_t kernel_set_proc_rootdir(pid_t pid, intptr_t vnode);`. Declared, and excluded by NOVA's threat model.
- etaHEN @dafa13b: src/README.md:91 and :120 (paraphrase: whether apps' sandboxes see /data is an optional activator setting).
- etaHEN @dafa13b: src/README.md:90 (paraphrase: FTP on 1337). There is a developer-access toggle at :124.
- etaHEN @dafa13b: src/Source Code/daemon/source/commands.cpp:192, `jailbreak_proc`. Resets a process's root view; NOVA does not.
- etaHEN @dafa13b: src/Source Code/util/source/ftp.c:388, `decrypt_self`. Key-bound (C) and out of scope.
- ProsperoMgr @231363b: src/source/backend/src/file_manager.cpp:26, `KernelUnsafe`. /dev, /proc, /sys and /kern panic the console when walked.
- ProsperoMgr @231363b: src/source/backend/src/file_manager.cpp:413 (paraphrase: probes /mnt/usb0-7, /mnt/ext0 and /mnt/ext1).
- ProsperoMgr @231363b: src/source/backend/src/titles.cpp:65 (paraphrase: installed apps live on /mnt/ext0 and /mnt/ext1).
- ProsperoMgr @231363b: src/source/backend/src/jailbreak.cpp:21, `EscalatePrivileges`
- nexHEN @0b15de9: src/source/common/headers/payload.h:46, `ftpsrv`. Also src/docs/configuration.md:54 and src/source/daemon/headers/mounts.h:24.
- NOVA-HEN: source/services/storage/storage.cpp:17, `if (!is_within(r.path, full)) return Outcome<std::string>::denied("path escapes root");`
- NOVA-HEN: source/platform/ps5/ps5_platform.cpp:87, `supported({"NOVA data directory only"})`
- NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:82, "storage only through allow-listed roots"
- nova-sdk: docs/PROTOCOL.md:323, "There is no shell, memory, process-control or arbitrary-path method"
- nova-sdk: docs/PROTOCOL.md:38, "more than 256 KiB is refused by the WebSocket layer"

**Absence search.**
- **Protocol.** No files method in §6 (:297-321); only COMPATIBILITY_MATRIX.md:100 names `files.*`.
- **Dialogs.** At file level, only libSceImeDialog.so and libSceNotification.so match "dialog" or "notif". At symbol level there are also sceSystemModalDialogOpen (libSceSystemService.so:376 (idx)), sceSystemServiceShowErrorDialog and sceKernelSendNotificationRequest. None is documented as an approval prompt.
- **Headers.** They declare no `sce*` identifier at all.

**Limitations.**
1. Reach depends on the loader's root view and credentials; NOVA must probe each root.
2. Mandatory exclusions: /data/nova, the activators' folders, and /dev, /proc, /sys, /kern.
3. Symlinks.
4. /mnt/ext0 (USB extended storage) and /mnt/ext1 (M.2) hold installed apps, so they should be read-only or limited to a subfolder.
5. No USB change event; NOVA must poll.
6. Transport limits.
7. USB filesystem semantics and permissions under NOVA's uid are unverified.

**Activator dependency.** Yes, for reach; etaHEN even makes /data visibility a setting. NOVA's /data/nova is assumed reachable (NOVA-HEN: source/platform/ps5/main.cpp:23), which is unverified.

**Firmware.** No list in v0.50. etaHEN limits its FTP's SELF decryption to 2.xx (src/README.md:77, paraphrase); that is a C feature and irrelevant to NOVA. No firmware-specific path note.

**How others do it.**
- **etaHEN.** Whole-filesystem FTP that also decrypts SELFs; it resets root views.
- **nexHEN.** A separate FTP payload.
- **ProsperoMgr.** An escalated file manager with a kernel-tree denylist. None of them uses an allowlist the way NOVA must.

**Verification.** Confirmed B. Corrections applied: jailbreak.cpp:38 became :21, and the PROTOCOL.md lines were updated. The verifier added libc.a as the PS5 source of openat and fstatat, the lstat export, and the nearest dialog export.

### 4.8 notify

#### notify, PS4: A by the stub-and-sample criterion (§1); a per-function exception under NOVA's header rule

**Finding.**
- **Documented by the SDK.** v0.9 stub-exports `sceKernelSendNotificationRequest` from libkernel.so and libkernel_sys.so. The SDK's own hello_world sample declares the prototype and a request structure (45 reserved bytes, then a 3075-byte message) and calls it to show a toast. A plain-text on-screen toast therefore uses only public SDK API documented by an SDK sample.
- **Done in v1.1, build verified only (needs hardware test before release).** Approved as a per-function exception (docs/COMPATIBILITY_MATRIX.md, "Per-function exceptions to the header rule"). After the Notifier has written the pairing code to stdout (still required, unchanged), it shows the same code as a plain toast, declared as in the hello_world sample. The call runs on a detached thread, never on the Bridge thread, at most one in flight, once per pairing, and only while that pairing is pending; a busy or failed call is dropped and stdout remains the only path. The code is never logged. The rich PS5 path is not used.
- **PS4, one run (nexHEN v1.05, firmware 11.00; HARDWARE_TEST_PLAN.md A13).** The toast appeared on the home screen, the call returned 0, and it did not stay in the notification list. Two earlier rounds with the same call showed no toast; the cause is not known.
- **Not done yet.** PS5; a toast during a game or with notifications silenced; a pairing left to expire.
- **Draft 1.2, build verified only, off by default.** `console.notify` (§5.3, nova-sdk PROTOCOL.md §10.3) and approval by on-screen code (§5.4 (a) "at pairing", PROTOCOL.md §10.4) use this same call (a notice in a toast slot of its own, a code in the pairing toast's), each behind its own `config.json` flag (`features.notify`, `features.screen_approval`). A code also uses it, without a flag, when standard output is not the loader's connection (PROTOCOL.md §10.7): the toast is then the only path, and pairing fails if the call does. Per-operation confirmation (`jobs.confirm`) is not done.
- **Icons.** Icon fields are known only from providers, and they are optional.

**Evidence.**
- ps4-payload-sdk v0.9: target/lib/libkernel.so:811 (idx), `sceKernelSendNotificationRequest`. Also libkernel_sys.so:74 (idx).
- ps4-payload-sdk v0.9: target/lib/libkernel_web.so:811 (idx), `sceKernelSendNotificationRequest`. The stub NOVA's payload links it from (its only kernel import is libkernel_web.sprx).
- ps4-payload-sdk v0.9: samples/hello_world/main.c:27, `int sceKernelSendNotificationRequest(int, notify_request_t*, size_t, int);`
- ps4-payload-sdk v0.9: samples/hello_world/main.c:21, `notify_request`. 45 reserved bytes, then a 3075-byte message.
- ps4-payload-sdk v0.9: samples/hello_world/main.c:37, `sceKernelSendNotificationRequest(0, &req, sizeof req, 0)`
- ps4-payload-sdk v0.9: target/lib/libSceUserService.so:65 (idx), `sceUserServiceGetNotificationSettings`
- nexHEN @0b15de9: src/source/common/source/system.cpp:461, `notify`. Calls `sceKernelSendNotificationRequest` on PS4 (:485). nexHEN declares its own prototype with an icon-capable structure (src/source/common/headers/sdk_defs.h:303, `sceKernelSendNotificationRequest`; structure at :74-79).
- etaHEN @dafa13b: src/Source Code/util/include/common_utils.h:204, `OrbisNotificationRequest`. The same total size as the SDK sample's structure (PS5 code).
- NOVA-HEN (before v1.1): source/platform/ps4/ps4_platform.cpp:148-151 (comment: the pairing code goes to stdout; "No on-screen notification API is declared in the SDK's public headers").
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:101, "on-screen notifications | none: no v1 method (`notifications.*` are Bridge-to-client notices, not on-screen)"
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:84, "declare no `sce*` function in their public headers". NOVA's basis covers headers only.
- NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:97-98, "The console UI for pairing codes and approvals is only as trustworthy as the hosting environment's notification path."
- nova-sdk: docs/PROTOCOL.md:318, "`notifications.list` / `notifications.acknowledge {id}` | `READ_SYSTEM` | `notifications`". These are Bridge-side, not on-screen.

**Absence search.**
- **Headers.** Ran `grep -rn -E 'sceKernelSendNotificationRequest|sceNotification|NotifyRequest|notify_request'` over v0.9 target/include. The only hit is the unrelated netnatm/sig/unidef.h:370.
- **Link stubs.**
  - There is no libSceNotification.so in the PS4 target/lib.
  - No PS4 stub exports any `sceSysUtil*` symbol.
  - The verifier's `notif|toast|SysUtil|MsgDialog|Dialog` scan found only the kernel call, UserService settings, ShellCore error dialogs and update helpers. None is a rich-toast or confirmation API.

**Limitations.**
- **Content.** Text only, per the sample. Icon fields are provider-only.
- **Delivery.** There is no delivery acknowledgement. The call can block (ProsperoMgr @231363b: src/source/backend/src/notify.cpp:196, paraphrase: a bounded queue drops the oldest entry if the call wedges), so it must run off the Bridge thread.
- **Spoofing.** Client text can imitate system messages. It needs a "NOVA" and client-name prefix, sanitising and rate limiting.
- **Visibility.** The toast is visible to anyone at the screen and in broadcasts or Remote Play. Whether notification settings suppress it during games is unknown. On PS4 (one run) it did not persist in the notification list; on PS5 that is unknown.
- **Not a confirmation.** It returns no answer.

**Activator dependency.** Only in that the loader hosts the process. No activator-specific step appears in any source.

**Firmware.** No claim. The sample has no firmware condition. nexHEN uses the call across its claimed 4.74 to 14.04 range. No firmware difference is cited.

**How others do it.**
- **nexHEN.** Calls it directly from its daemon (system.cpp:485), and also resolves it inside its ShellUI worker. NOVA does not need the ShellUI route.
- **GoldHEN.** Binary only.

**Verification.** Confirmed A. Corrections applied:
- COMPATIBILITY_MATRIX.md:97 became :101.
- :99 and :133-134 became :103-104 and :137-139.
- PROTOCOL.md:237 became :318, and :116 became :162 (desktop default).

The verifier tested B and C against A. The provider-only icon fields are optional. The ShellUI resolution is an activator-side path that NOVA does not need. The remaining concerns are design choices, not platform limits.

#### notify, PS5: A by the stub-and-sample criterion (§1); a per-function exception under NOVA's header rule

**Finding.** The pinned v0.50 offers two documented paths.
- **Plain.** `sceKernelSendNotificationRequest`, stub-exported and used by the SDK's hello_world and notify_debug samples.
- **Rich.** `sceNotificationSend`, exported by the PS5-only libSceNotification.so stub and used by the SDK's notify sample, which sends an `InteractiveToastTemplateB` JSON as the system user.
- **Documentation.** Both prototypes are declared in samples, not in headers.
- **Done in v1.1, build verified only (needs hardware test before release).** NOVA uses only the plain `sceKernelSendNotificationRequest`, for the pairing code, exactly as on PS4 (above); the rich `sceNotificationSend` is not used.
- **Not done yet.** Any run on a console (the same open questions as PS4).

**Evidence.**
- ps5-payload-sdk v0.50: target/lib/libkernel.so:492 (idx), `sceKernelSendNotificationRequest`. Also libkernel_sys.so:491 (idx).
- ps5-payload-sdk v0.50: target/lib/libkernel_web.so:617 (idx), `sceKernelSendNotificationRequest`. The stub NOVA's payload links it from.
- ps5-payload-sdk v0.50: target/lib/libSceNotification.so:1 (idx), `sceNotificationSend`. Also :2 (idx) `sceNotificationSendById`, which has no sample and no provider use.
- ps5-payload-sdk v0.50: samples/notify/main.c:25, `int sceNotificationSend(int userId, bool isLogged, const char* payload);`
- ps5-payload-sdk v0.50: samples/notify/main.c:84, `sceNotificationSend(SCE_NOTIFICATION_LOCAL_USER_ID_SYSTEM, true, toast_tmpl)`. The system user is defined at :22.
- ps5-payload-sdk v0.50: samples/notify/main.c:31, `"viewTemplateType": "InteractiveToastTemplateB"`
- ps5-payload-sdk v0.50: samples/notify/main.c:53, `"actionType": "DeepLink"`. The action opens a URL and does not call back to NOVA.
- ps5-payload-sdk v0.50: samples/notify/Makefile:28, `-lSceNotification`
- ps5-payload-sdk v0.50: samples/notify_debug/main.c:27, `int sceKernelSendNotificationRequest(int, notify_request_t*, size_t, int);`. Also samples/hello_world/main.c:27.
- ps5-payload-sdk v0.50: target/lib/libSceUserService.so:132 (idx), `sceUserServiceGetNotificationSettings`
- ProsperoMgr @231363b: src/source/backend/src/notify.cpp:139, `sceNotificationSend`. Falls back to `SendPlainToast` (:164) when the rich call fails, and uses a bounded queue (:167-196). It writes its icon to disk first (:62, `EnsureIconOnDisk`).
- etaHEN @dafa13b: src/Source Code/daemon/source/main.cpp:424, `sceNotificationSend`. It also uses a plain toast with a system icon URI (src/Source Code/util/source/common_utils.c:193, paraphrase), which is not SDK-documented.
- nexHEN @0b15de9: src/source/common/source/system.cpp:545, `sceNotificationSend`. Plain fallback at :553.
- NOVA-HEN (before v1.1): source/platform/ps5/ps5_platform.cpp:138-141 (comment: the pairing code goes to stdout).
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:101, "not planned for v1: no declared notification API; the pairing code goes to stdout"

**Absence search.**
- **Headers.** The same grep as for PS4 over v0.50 target/include: only the unrelated unidef.h:370.
- **Documentation of the JSON.** The JSON schema is documented only by samples/notify/main.c.
- **Dialogs.** Dialog exports exist (libSceImeDialog.so:3 (idx) `sceImeDialogInit`; libSceSystemService.so:376 (idx) `sceSystemModalDialogOpen`), but there is no sample and no MsgDialog.

**Limitations.**
- **Template.** The fields are known only from the sample and providers.
- **Rich path.** Providers treat the rich call as fallible and fall back to the plain one.
- **Blocking.** Calls can block, so they need an off-thread bounded queue.
- **Client text.** Must be prefixed, sanitised and rate-limited.
- **Not a confirmation.** The interactive action only deep-links.
- **Icons.** Icon URLs must point at files on the console.

**Activator dependency.** Only in that the loader hosts the process and libSceNotification must be loadable there. The sample links it directly.

**Firmware.** No claim. No source names a firmware where libSceNotification or the template differs.

**How others do it.** ProsperoMgr, etaHEN and nexHEN all send rich toasts as the system user, and ProsperoMgr and nexHEN fall back to the plain toast.

**Verification.** Confirmed A. COMPATIBILITY_MATRIX.md:97 became :101 and PROTOCOL.md:237 became :318. The verifier noted that "isLogged=true keeps the toast in the notification list" is inferred from the parameter name, not documented. It moves to the open questions.

### 4.9 rpStreamable ("the screen is Remote-Play-streamable" signal)

#### rpStreamable, PS4: C (proxy B)

**Finding.**
- **No getter.** v0.9 declares no `sce*` function in its headers. Its stubs export no getter that says whether the screen on display can be streamed, and v0.9 has no libSceRemoteplay stub at all.
- **Why C.** Streamability is state kept by the console's Remote Play service. No pinned symbol reports it, so learning it means reading another process's private state.
- **The weaker proxy.** v0.9 does export weaker signals: a Remote Play status getter (semantics undocumented), a user setting, and focus and foreground-app getters. Offered as a separate "Remote Play status plus focused app" capability, they would be B, but they do not answer the question.

**Evidence.**
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:406 (idx), `sceShellCoreUtilGetRemotePlayStatus`. No prototype; semantics undocumented.
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:109 (idx), `sceShellCoreUtilSetRemotePlayStatus`. A setter; NOVA must never call it.
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:178 (idx), `sceSystemServiceGetAppFocusedAppStatus`. Also :325 (idx) `sceLncUtilGetAppFocusedAppStatus`.
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:276 (idx), `sceSystemServiceGetAppIdOfBigApp`. Also :96 (idx) `sceLncUtilGetAppTitleId`, and :114 (idx) `sceShellCoreUtilGetUserFocus`.
- ps4-payload-sdk v0.9: target/lib/libSceSystemService.so:275 (idx), `sceShellCoreUtilIsRemotePlayCpuBudgetAcquired`. Also :101 (idx) `sceShellCoreUtilPreNotifyOfRemotePlay`. Both added by the verifier; neither reports streamability.
- ps4-payload-sdk v0.9: target/lib/libSceUserService.so:227 (idx), `sceUserServiceGetIsRemotePlayAllowed`. A user setting, not per screen. The setter at :370 (idx), `sceUserServiceSetIsRemotePlayAllowed`, must never be called.
- ps4-payload-sdk v0.9: target/include/ps4/kernel.h:89, `uint32_t kernel_get_fw_version(void);`. The console headers declare nothing about Remote Play.
- ps4-payload-sdk v0.9: samples/browser/main.c:27, `int sceSystemServiceLaunchWebBrowser(const char *uri, void*);`. The self-declared prototype pattern; see also samples/browser/Makefile:30.
- ps4-payload-sdk v0.9: samples/hello_dlfcn/main.c:52, `dlopen("/system/common/lib/libSceRandom.sprx", RTLD_LAZY)`. Run-time resolution is documented only for libSceRandom.
- ps-payload-sdk source @b592afb: sce_stubs/ps4/libSceRemoteplay.c:134, `sceRemoteplayProhibit`. Also :62, `sceRemoteplayGetRemoteplayStatus`. Unpinned only, and even there it has status getters but no prohibition getter.
- ps-payload-sdk source @b592afb: crt/ps4/kernel_offsets.c:528 (paraphrase: the Remote Play system binaries differ between 5.56 and 6.00). Any private-state route would be tied to one firmware.
- nexHEN @0b15de9: src/source/common/source/process.cpp:307, `sceSystemServiceGetAppIdOfBigApp`. Inside `front_app`, in the PS4 branch (:304).
- nexHEN @0b15de9: src/source/common/headers/sdk_defs.h:286, `sceSystemServiceGetAppIdOfBigApp`. Self-declared. Also used at src/source/shellui/features/source/readings.cpp:77.
- ps4_remote_pkg_installer @f128341: src/util.c:11, `sceSystemServiceParamGetInt`. Its only SystemService use.
- GoldHEN public repo @3bb36e7: src/README.md:33 (paraphrase: a Remote Play enabler feature) and :32 (paraphrase: never disable screenshot). Handling Remote Play and capture restrictions is activator territory.
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:95, "\"screen is Remote-Play-streamable\" signal | none: no v1 event"
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:137-139, "never replaced by made-up data". This rules out a hard-coded list of titles as a substitute.
- NOVA-HEN: source/platform/ps4/ps4_platform.cpp:144, `supported_events() const override { return {}; }`
- nova-sdk: docs/PROTOCOL.md:336-339 (§8 event list: no streamability event).
- nova-sdk: docs/PROTOCOL.md:383-384, "minors are additive (new methods, optional fields, events, capabilities, scopes, error codes)"

**Absence search.**
- **Headers.** Ran `grep -rniE "remote ?play|remoteplay"` and `grep -rnE "\bsce[A-Z]"` over v0.9 target/include: 0 hits. The verifier's `remote.?play|rplay|sceRemote|BigApp|FocusedApp|streamable` found only a libc++ type trait.
- **Link stubs.**
  - Ran `nm -D --defined-only` over every .so, filtered with `remote|streaming|prohibi|rplay|focus|foreground|BigApp|AppStatus|hdcp|stream`. Only status, focus, setting and setter symbols turned up.
  - Ran `grep -iE "GetProhibit|IsProhibit|Prohibited|Streamable|CanStream|IsStreaming|Inhibit|Restrict"`: only an unrelated port-restriction token.
  - `ls libSceRemoteplay*`: none. `strings | grep sceRemoteplay`: 0 hits.
  - The verifier checked the capture and broadcast exports (`ScreenShot|VideoRecording|GameLiveStreaming|Capture|Broadcast|Gls`): only broadcast status.
- **Samples.** 0 hits.
- **Secondary stubs.** No prohibition getter.
- **References.** No PS4 provider touches Remote Play status or prohibition.
- **Nearest existing.** The status, focus and setting getters above.

**Limitations.**
- **Exact signal.** None within the project.
- **Proxy.**
  - No prototype or return-value meaning for the status or focus getters in any in-scope source.
  - The big-app id names the running game, which is not necessarily what is on screen.
  - The proxy never says "streamable".
  - A title blocklist would be made-up data.
  - Polling only.
  - The richer `sceRemoteplay*` getters are not stubbed in v0.9, and resolving them would be C.

**Activator dependency.**
- **Exact signal.** Would need cross-process access that only an activator's kernel-level or injection facilities give.
- **Proxy.** Needs only the loader; whether the calls succeed from the payload's process is unverified.

**Firmware.** v0.9 claims none. nexHEN claims 4.74 to 14.04. GoldHEN ships per-firmware binaries for 5.05, 6.72 and 9.00. NOVA's only listed PS4 target is ps4-11.00 (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:21).

**How others do it.**
- **nexHEN.** Derives the front app from the big-app id, with no Remote Play API.
- **ps4_remote_pkg_installer.** No focus or Remote Play use.
- **GoldHEN.** Handles Remote Play availability as an activator feature.
- No provider exposes a streamable signal.

**Verification.** Confirmed C. Corrections applied:
- COMPATIBILITY_MATRIX.md:91 became :95, :79 became :83-84, and :133 became :137-139.
- PROTOCOL.md:255 became :336-339 and :283 became :383-384.
- In the prose: :17 became :21, :99 became :103-104, :114 became :118.

The verifier added the CPU-budget, pre-notify and SetIsRemotePlayAllowed symbols, and GoldHEN's activator features. It also noted that "the state lives only inside the Remote Play service" is an inference, because prohibition is reachable only through setters. That does not change the class.

#### rpStreamable, PS5: C (proxy B)

**Finding.**
- **Only setters for prohibition.** v0.50 stub-exports libSceRemoteplay (43 symbols), but all four prohibition entry points are setters: `sceRemoteplayProhibit`, `sceRemoteplayProhibitStreaming`, `sceRemoteplaySetProhibition` and `sceRemoteplaySetProhibitionForVsh`. These are how an app or the system marks its screen as not streamable.
- **No prohibition getter.** No exported getter reports that state. The getters that exist cover the session, the connection and the mode.
- **Why C.** Knowing whether the current screen is streamable means reading the Remote Play service's private state.
- **The weaker proxy.** "Remote Play session active plus focused app/title" would be B. Its foreground-title part is used by three providers, but it does not answer the question.
- **What would change the class.** A documented source showing that an exported status getter carries a prohibition field would move PS5 to B.

**Evidence.**
- ps5-payload-sdk v0.50: target/lib/libSceRemoteplay.so:40 (idx), `sceRemoteplayProhibit`. A setter, not a query.
- ps5-payload-sdk v0.50: target/lib/libSceRemoteplay.so:10 (idx), `sceRemoteplayProhibitStreaming`
- ps5-payload-sdk v0.50: target/lib/libSceRemoteplay.so:42 (idx), `sceRemoteplaySetProhibition`
- ps5-payload-sdk v0.50: target/lib/libSceRemoteplay.so:5 (idx), `sceRemoteplaySetProhibitionForVsh`
- ps5-payload-sdk v0.50: target/lib/libSceRemoteplay.so:15 (idx), `sceRemoteplayServerLock`. Changes state; never call. Added by the verifier.
- ps5-payload-sdk v0.50: target/lib/libSceRemoteplay.so:1 (idx), `sceRemoteplayGetRemoteplayStatus`. Also :19 (idx) `GetConnectionStatus`, :35 (idx) `IsRemotePlaying`, :17 (idx) `GetOperationStatus` and :37 (idx) `GetRpMode`; all undocumented.
- ps5-payload-sdk v0.50: target/lib/libSceRemoteplay.so (strings) row 46, `libSceRemoteplay.sprx`
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:204 (idx), `sceSystemServiceGetRemoteplayStatus`. Also :147 (idx) `sceShellCoreUtilGetRemotePlayStatus`.
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:314 (idx), `sceSystemServiceGetAppFocusedAppStatus`. Also :478 (idx) `sceLncUtilGetAppFocusedAppStatus`, :336 (idx) `sceSystemServiceGetAppIdOfRunningBigApp` and :509 (idx) `sceSystemServiceGetAppTitleId`.
- ps5-payload-sdk v0.50: target/lib/libSceSystemService.so:490 (idx), `sceShellCoreUtilIsRemotePlayCpuBudgetAcquired`. Also :464 (idx) `sceShellCoreUtilPreNotifyOfRemotePlay`. Added by the verifier.
- ps5-payload-sdk v0.50: target/lib/libSceUserService.so:320 (idx), `sceUserServiceGetIsRemotePlayAllowed`. Also :428 (idx) `sceUserServiceGetPlayingBigAppTitleId`. The setter at :432 (idx), `sceUserServiceSetIsRemotePlayAllowed`, must never be called.
- ps5-payload-sdk v0.50: target/lib/libSceVideoOut.so:105 (idx), `sceVideoOutControlHdcpEncryption`. A protected-output control, not a query; NOVA must never touch it.
- ps5-payload-sdk v0.50: samples/browser/main.c:29, `int sceSystemServiceLaunchWebBrowser(const char *uri, void*);`. Also samples/install_app/payload.c:21.
- ps5-payload-sdk v0.50: target/include/ps5/kernel.h:59, `uint32_t kernel_get_fw_version(void);`
- ps5-payload-sdk source @6dfb63e: crt/rtld_sprx.c:244, `sceKernelLoadStartModule`. The SDK runtime loads a needed system module itself. Also sce_stubs/libSceRemoteplay.c:134, `sceRemoteplayProhibit`, the same symbol set with no getter.
- etaHEN @dafa13b: src/Source Code/shellui/src/RemotePlay.cpp:74, `sceRemoteplayInitialize`. Also :88, `sceRemoteplayGeneratePinCode`. PIN-code registration, run inside ShellUI; it never queries prohibition.
- etaHEN @dafa13b: src/Source Code/shellui/src/prx.cpp:840, `get_module_handle`. Resolves the functions itself inside a system process. Self-declared prototypes are at src/Source Code/shellui/src/external_symbols.cpp:32 and src/Source Code/fps_elf/src/external_symbols.cpp:28.
- etaHEN @dafa13b: src/Source Code/shellui/src/RemotePlay.cpp:60, `sceRegMgrGetInt_hook`. Reads a Remote Play enable flag through its own registry hook; private, and an enable flag, not per-screen state.
- etaHEN @dafa13b: src/Source Code/daemon/source/commands.cpp:363, `sceSystemServiceGetAppIdOfRunningBigApp`. Also :369, `sceSystemServiceGetAppTitleId`.
- etaHEN @dafa13b: src/Source Code/util/include/error_translator.hpp:7056 (paraphrase: Remote Play error names show the service refusing connections for system reasons). Error names only; no query.
- nexHEN @0b15de9: src/source/common/source/process.cpp:324, `app_tid`. Uses the big-app id plus the title id.
- nexHEN @0b15de9: src/source/common/headers/sdk_defs.h:287, `sceSystemServiceGetAppIdOfRunningBigApp`. Self-declared.
- ProsperoMgr @231363b: src/source/backend/src/titles.cpp:838, `GetRunningTitleId`. No Remote Play use.
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:95, "\"screen is Remote-Play-streamable\" signal"
- NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:86, "`mdbg.h` and (PS5) `iommu.h`, which the NOVA Runtime does not use (kernel and debugger memory access)"
- NOVA-HEN: source/platform/ps5/ps5_platform.cpp:134, `supported_events() const override { return {}; }`
- NOVA-HEN: docs/ECOSYSTEM.md:42, "Remote Play never depends on the NOVA Bridge."

**Absence search.**
- **Headers.** Ran `grep -rniE "remote ?play|remoteplay"` and `"\bsce[A-Z]"` over v0.50 target/include, including private/: 0 hits.
- **Link stubs.**
  - `nm -D --defined-only libSceRemoteplay.so` lists 43 symbols. The prohibition symbols are setters only; there is no Get or Is prohibition symbol.
  - The same filters as for PS4, over all stubs: only status, focus, setting, setter, HDCP-control and broadcast symbols.
- **Samples.** 0 hits.
- **Unpinned source.** Same symbol set, no getter.
- **References.** Only etaHEN's PIN-registration functions.
- **Nearest existing.** GetRemoteplayStatus, IsRemotePlaying, GetConnectionStatus, the SystemService status getter, the focus getter and the big-app getter.

**Limitations.**
- **Exact signal.** None within the project.
- **Proxy.**
  - No prototypes or return-value meanings for the status and focus getters, and no reference calls them.
  - It is unknown whether libSceRemoteplay needs initialising, or accepts calls from a payload process at all; etaHEN calls it only from inside ShellUI.
  - The big-app title is not necessarily what is on screen, and nexHEN falls back to the ShellUI title when no game runs.
  - The proxy never says "streamable".
  - A blocklist would be made-up data.
  - Polling only.

**Activator dependency.**
- **Exact signal.** Would need the activator's kernel-level or system-process-injection facilities.
- **Proxy.** Needs only the loader; whether the module loads and answers in the payload's process is unverified.

**Firmware.** v0.50 claims none. nexHEN claims "any with a kernel exploit". etaHEN's README gives no range. NOVA's only listed PS5 target is ps5-11.00 (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:22).

**How others do it.**
- **etaHEN.** Remote Play only for PIN registration, through symbols it resolves inside ShellUI.
- **etaHEN, nexHEN and ProsperoMgr.** All derive the foreground title from the big-app id.
- No provider exposes a streamable signal.

**Verification.** Confirmed C. Line corrections:
- COMPATIBILITY_MATRIX.md:91 became :95 and :81 became :86.
- PROTOCOL.md:255 became :336-339.
- In the prose: :18 became :22, :99 became :103-104, :114 became :118, :131 became :135.

The verifier added ServerLock, SetIsRemotePlayAllowed and the second etaHEN prototype copy. It confirmed that the status getters cannot be called a streamability signal without a documented source.

## 5. Roadmap

### 5.0 How the order was chosen

Versions are ordered by risk first: anything that changes console state comes after anything that does not. Within a risk tier, they are ordered by value to the apps. Install is the apps' first priority (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:92). But every destructive or privileged item needs an on-console approval that NOVA does not have. A provider with no way to ask never grants a privileged scope (nova-sdk: docs/PROTOCOL.md:163-165), and both console backends refuse today (NOVA-HEN: source/platform/ps4/ps4_platform.cpp:160; source/platform/ps5/ps5_platform.cpp:150).

The only A item, notify, is also what makes such an approval possible. So it comes first, then the approval route, then install.

### 5.1 Gates before any of this (v1.0)

- **G1: protocol v1.0 frozen.** It is currently a freeze candidate (nova-sdk: CHANGELOG.md:17). Every addition below is a 1.x minor: new methods, optional fields, events, capabilities, scopes and error codes are all additive (nova-sdk: docs/PROTOCOL.md:383-384).
- **G2: the API rule decided.** The maintainer either keeps "a function declared in a public SDK header" (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:103-104), or adopts this study's rule: header-declared or stub-exported; A when an SDK sample declares the prototype, B when only references do. With the current rule, only v1.2's files and klog parts and v1.5's save-container copies can go ahead.
- **G3: baseline on hardware.** The existing v1 Bridge passes NOVA-HEN: docs/HARDWARE_TEST_PLAN.md on each console. Partial runs on one PS4 so far, no conformance run, nothing on a PS5 (NOVA-HEN: docs/HARDWARE_TEST_PLAN.md section 10).

### 5.2 What every version needs

- **NOVA-SDK contract.** New scope names in PROTOCOL.md §4.1 (:156-165). Rows in the §6 method table (:297-321). Events in §8 (:334-341). Schemas in `protocol/schemas` (`params`, `job`, `capability-manifest`). Result shapes in Appendix B. The protocol minor bump. The SDK is released only after the contract for that minor is frozen.
- **nova-conformance.** One check group per capability, covering:
  - the order of checks: `CAPABILITY_UNSUPPORTED` before `PERMISSION_DENIED` (nova-sdk: docs/PROTOCOL.md:142-145);
  - scope denial;
  - parameter validation;
  - job lifecycle and cancel semantics;
  - "never a fake success" (:295).
- **Mock bridge.** Fixture support for each new method and event, as a development aid.
- **NOVA-HEN.**
  - A host-simulated provider and tests.
  - The console backends, per console.
  - `limitations` strings in the capability manifest (nova-sdk: docs/PROTOCOL.md:285-295).
  - Matrix rows updated per console.
- **NovaProvider.** Mapping added to nova-sdk: docs/PROVIDER.md §6.1 (today all eight capabilities are "always `unsupported`", :129).
- **Hardware.** The maintainer runs the new test-plan steps on PS4 and on PS5 separately, and records firmware and activator. A row becomes Device verified only from a filled-in results sheet for that console, and nothing carries over from one console to the other (NOVA-HEN: docs/HARDWARE_TEST_PLAN.md:239-246).

### 5.3 v1.1: on-screen notices (low risk)

- **Capabilities.** notify on PS4 (A) and PS5 (A).
- **Bridge method.** `console.notify {text}` returns `{}`. Capability id `console.notify`. No event.
  - v1.1 uses the plain path only, the one both consoles' samples document. The PS5 rich template can come later as an optional `style` member (additive).
- **Scope.** New `NOTIFY_CONSOLE`. It is not in the `tv` default. It may join the `desktop` default at the maintainer's choice. It needs no console approval, because it changes no console state.
- **Internal change (no method).** The Notifier also shows the pairing code as a toast. §4.2 already lets the provider use its "local output channel" (nova-sdk: docs/PROTOCOL.md:175-181), and clients still must not promise an on-screen code. The threat model already lists the pairing code's place as "console screen only, 120 s" (NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:25). A code on the TV is also visible to anyone watching through Remote Play or a broadcast, so the loader output stays a channel and the toast is shown only while a pairing window is open.
- **Safety.**
  - Text is prefixed with "NOVA" and the client name, stripped of control characters and length-capped.
  - Toasts are rate-limited per device and for the whole console.
  - Calls run off the Bridge thread through a bounded queue, because the call can block.
- **Console confirmation.** None. A toast is not a confirmation: it returns no answer.
- **Exit criteria.**
  - Conformance `notify.*` checks pass on host-sim.
  - On each console: a Bridge toast appears and the pairing code is visible on the TV.
  - The results record whether the toast stays in the notification list and whether it shows during a game.
  - Matrix row 8 becomes Device verified per console.
  - NovaProvider `notify` maps to `console.notify`.

### 5.4 v1.2: console approval and read-only views (low to medium risk)

**(a) Approval by a code shown on screen.** This is the enabler for v1.3 to v1.5. It is NOVA-side and uses v1.1.

- **At pairing.** When `requested_scopes` contains a privileged scope, NOVA sends the code only to the on-screen toast, not to stdout, together with the client name and the privileged scopes requested. A correct pairing proof is then the console-side approval that §4.1 asks for (:163-165). `confirm_elevated_scopes` stops returning `false` only on a console where this path passed the hardware test. Side effect: `auth.devices` (`ADMIN_OPERATIONS`) becomes grantable on consoles (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:53).
- **Per operation.** A destructive method returns a Job (§7). The job waits in state `queued` with `phase: "awaiting_confirmation"`, and NOVA shows a toast describing the action and a fresh code.
  - New method `jobs.confirm {job_id, code}`: only the device that created the job may confirm.
  - Three wrong codes or 120 s make the job `cancelled`.
  - No new job state is added, so §7 stays compatible. A new capability id, `jobs.confirm`, is added.
- **Risks to accept or reject.**
  - Anyone who can see the screen (including Remote Play viewers and broadcasts) can read the code.
  - A toast suppressed during games or by notification settings makes approval fail closed.
  - The threat model already flags the notification path (NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:97-98).

**(b) files, read-only (B, both consoles).**

- **Bridge methods.**
  - `files.roots` returns `{roots:[{id, writable, available, free_bytes?}]}`.
  - `files.list {root, path?, cursor?, limit?}` is paginated, with `limit` ≤ 200 (nova-sdk: docs/PROTOCOL.md:48).
  - `files.stat {root, path}`.
  - Capability `files.read`.
- **Bytes.** `files.read` (the bytes) waits for the transfer decision, because of nova-sdk: docs/PROTOCOL.md:23 and :38 (open question 6).
- **New event.** `files.roots_changed {}`, from getmntinfo polling. `storage.changed` means NOVA's own storage (:353).
- **Scope.** New `READ_FILES`: requested explicitly, not in the `tv` default.
- **Console gate (done, build verified only).** The PS4/PS5 backends are off unless `config.json` sets `features.files`; with it off the manifest reports `files.read` unsupported. It stays off by default until a hardware run (HARDWARE_TEST_PLAN.md A14) proves it and the maintainer approves. `files.roots_changed` also fires on a free-space move of 64 MiB (nova-sdk PROTOCOL.md §10.1).
- **Roots.**
  - Chosen by the maintainer, probed at start, `available:false` when unreachable.
  - Never /dev, /proc, /sys or /kern; never /data/nova's secrets; never the activators' folders.
  - Containment: realpath plus O_NOFOLLOW on top of the lexical `is_within`.

**(c) klog, read-only (B, both consoles).**

- **Bridge method.** `klog.read {cursor?, limit?}` returns a page of `{ts, text}` from a NOVA ring buffer. The buffer is fed by a TCP client of the activator's klog service on 127.0.0.1:3232 when that service is present.
- **No direct device reader in v1.2.** It would take lines away from the user's own tools.
- **Capability.** `klog.read`, with the limitation "relay of the activator's klog service; unavailable when that service is off".
- **No event,** to avoid flooding.
- **Scope.** New `READ_KERNEL_LOG`. Not in any default, because the content is system-wide and unredacted, unlike `diagnostics.getLogs` (nova-sdk: docs/PROTOCOL.md:316). The proposal is approval at pairing through (a).

**(d) Discovery probe, read-only (A, both consoles; off by default).**

- **Bridge method.** `discovery.probe {}` (nova-sdk PROTOCOL.md §10.5): a fixed list of 14 keys, among them nine sysctl values read by MIB with `sysctl()`, the call `os_release()` already makes. No sysctl is written; no key outside the list is read for it.
- **Why A.** A read of public, SDK-declared values that changes nothing. It is still off by default (`features.discovery`) because values may carry personal data; redaction v1 runs in NOVA before the reply is built, and the log gets statuses only.
- **Scope.** New `READ_DISCOVERY`, opt-in, no approval.
- **State.** Build verified only; HARDWARE_TEST_PLAN.md A18 records which keys exist per firmware.

**(e) Free disk space, read-only (A, both consoles; off by default).**

- **Bridge method.** `storage.getSpace {disk}` (nova-sdk PROTOCOL.md §10.6): free and total bytes of the internal disk, the external one or a USB drive, by name.
- **Why A.** `statfs()` is declared in both SDKs (ps4-payload-sdk v0.9: target/include/sys/mount.h:960; ps5-payload-sdk v0.50: target/include/sys/mount.h:947). NOVA already calls it for its data directory and the USB roots.
- **Not proven.** The places (`/user`, `/mnt/ext0`, `/mnt/usb0..7`) come from community projects, not from the SDKs, and an activator may not let a payload see one of them. `statfs()` on a place with nothing mounted answers for the parent's file system, so the numbers count only when `f_mntonname` is the place itself.
- **Scope.** The existing `READ_TELEMETRY`; no new pairing. Off by default (`features.disk_space`) until a hardware test.
- **State.** Build verified only; HARDWARE_TEST_PLAN.md A19.

**Exit criteria for v1.2.**
- Conformance covers:
  - the confirmation flow (wrong code, expiry, another device);
  - root listing, path escapes and symlink escapes;
  - klog paging.
- On each console: approval by code is exercised, root availability is recorded under each activator tested, and the klog relay is exercised.

### 5.5 v1.3: install and install queue (high value, medium risk)

- **Capabilities.** install on PS4 (B) and PS5 (B); installQueue on PS4 (B) and PS5 (B). Each console is gated separately.
- **Bridge.**
  - `packages.install {url}` or `{root, path}` returns a Job of kind `packages.install`. `idempotency_key` is supported (nova-sdk: docs/PROTOCOL.md:76, :331-332). Capability `packages.install`.
  - The queue reuses `jobs.list`, `jobs.get`, `jobs.cancel` and the `job.*` events (:320-321, :329-331). Capability `packages.queue`, with limitations per console:
    - PS4: "cancel only before hand-off". `jobs.cancel` on a job already handed over answers `CONFLICT` (:115).
    - PS5: cancel through `sceAppInstUtilCancelInstall` where the console has it, otherwise as on PS4.
  - No pause or resume methods; ConsoleProvider does not ask for them.
- **PS4 flow.** For a URL, NOVA downloads into a staging folder under /data/nova after a free-space check (statfs), then installs from the local path and deletes the staged file.
- **PS5 flow.** A URL goes to the installer as is. A local path is accepted only from an allow-listed root.
- **Jobs.** Polling must not block the single JobManager worker (NOVA-HEN: docs/ARCHITECTURE.md:99). After a restart, jobs re-attach by content id or fail (:111).
- **Errors.** A refusal is a typed error (`BACKEND_ERROR` or `CAPABILITY_UNAVAILABLE`), never a fake success.
- **Scope.** New `MANAGE_PACKAGES`: never in a default, approved on the console at pairing (v1.2a).
- **Console confirmation.** Scope-level approval, plus an informational toast when an install starts. Per-install confirmation is optional.
- **Decisive hardware gate.** Does the installer accept a homebrew pkg from NOVA's process under the rights the loader gives it?
  - On PS5, every reference changed its credentials first. If the PS5 installer refuses NOVA, PS5 install is C for NOVA, stays out, and the matrix says so.
  - On PS4, no reference called this function at all, so the same test decides there too.
- **Exit criteria.**
  - Conformance passes on host-sim with simulated refusals.
  - On each console, firmware and activator tested: one of the maintainer's own homebrew pkgs is installed by path, and by URL where offered; a refusal surfaces as a typed error; cancel behaves as the manifest states.
  - NovaProvider `install` and `installQueue` are switched on per console only after that console passes.

### 5.6 v1.4: uninstall and rest mode (destructive or interruptive)

**uninstall (B, both consoles).**
- `packages.uninstall {title_id}` returns a Job that requires per-operation confirmation (`jobs.confirm`).
- Limited to titles NOVA installed (a ledger in /data/nova), unless the maintainer decides otherwise.
- Games and apps only; the add-on, patch and theme variants are left out.
- Capability `packages.uninstall`. Scope `MANAGE_PACKAGES`.

**rest mode (B, both consoles).**
- `power.getState` (`READ_SYSTEM`) returns `{rest_mode_enabled?, state?, nova_busy}` and never guesses "download running". Capability `power.state`.
- `power.enterRest` returns a Job that requires per-operation confirmation. After confirmation, the job completes and its event goes out before NOVA calls the standby function, after a short delay. Capability `power.rest`.
- New event `power.changed {state}`, only for states NOVA observes.
- New scope `MANAGE_POWER`: never default, approved at pairing. `ADMIN_OPERATIONS` already means device management (nova-sdk: docs/PROTOCOL.md:302-303).

**Exit criteria.**
- On each console: uninstalling a homebrew title that NOVA installed.
- The EnterStandby argument settled by test.
- NOVA's state after wake recorded (whether it rebinds port 7710).
- NovaProvider `uninstall` and `restMode` switched on per console only after passing.

### 5.7 v1.5: file writes and save containers (destructive to user data)

**File writes (B, both consoles).**
- **Methods.** `files.mkdir`, `files.rename`, `files.delete`, `files.copy {from_root, from_path, to_root, to_path}` (a Job: a copy between roots on the console needs no bytes on the Bridge), and `files.write` once the transfer decision is made.
- **Capability.** `files.write`.
- **Scope.** New `WRITE_FILES`: never default, approved at pairing.
- **Confirmation.** Per operation for delete and overwrite.
- **Prerequisite.** A change to NOVA's storage rule (NOVA-HEN: docs/ARCHITECTURE.md:105). Start with writes inside a NOVA-owned subfolder of each root. /mnt/ext0 and /mnt/ext1 are read-only.

**Save containers (B, both consoles).**
- **Methods.**
  - `saves.list {cursor?, limit?}` lists the foreground user's containers only.
  - `saves.backup {save_id, root}` returns a Job that copies the opaque container to an allow-listed root.
  - `saves.restore {backup_id}` returns a Job that requires per-operation confirmation. It is refused while the title runs, and only for the same user and console, with image and key together.
- **Capabilities.** `saves.list`, `saves.backup`, `saves.restore`.
- **Scopes.** New `READ_SAVES` (not in the `tv` default) and `MANAGE_SAVES` (never default, approved at pairing).
- **Exit criteria.** On each console: /user/home is reachable under each activator tested (otherwise `CAPABILITY_UNAVAILABLE`), and a backup-and-restore round trip completes with a test save on a test account.

### 5.8 Not planned

- **rpStreamable.** C on both consoles; see §6 and §7.
- **The proxy `remoteplay.status`.** B, but not recommended: it does not answer the question, and it rests on getters whose meaning no source documents.
- **Save contents.** Out; see §6.

### 5.9 Scope summary (proposed)

| Scope | Default | Console approval | Used by |
|---|---|---|---|
| `NOTIFY_CONSOLE` | desktop at the maintainer's choice; never tv | no | `console.notify` |
| `READ_FILES` | no | no | `files.roots`, `files.list`, `files.stat`, `files.read` |
| `READ_KERNEL_LOG` | no | yes (pairing) | `klog.read` |
| `READ_DISCOVERY` | no (opt-in) | no | `discovery.probe` |
| `PAIR_REMOTE_PLAY` | no | yes (pairing) | `remoteplay.users`, `remoteplay.register.*` (draft 1.2, asked for after this study) |
| `MANAGE_PACKAGES` | no | yes (pairing) + per-operation for uninstall | `packages.install`, `packages.uninstall` |
| `MANAGE_POWER` | no | yes (pairing) + per-operation | `power.enterRest` |
| `WRITE_FILES` | no | yes (pairing) + per-operation for delete/overwrite | `files.*` writes |
| `READ_SAVES` | no (never tv) | no | `saves.list`, `saves.backup` |
| `MANAGE_SAVES` | no | yes (pairing) + per-operation | `saves.restore` |

Existing scopes reused: `READ_SYSTEM` (`power.getState`, `jobs.get`, `jobs.list`, events), `READ_TELEMETRY` (`storage.getSpace`) and `MANAGE_JOBS` (`jobs.cancel`).

### 5.10 Design proposal: file bytes and opaque save copies (no code)

Status: proposal only. Nothing below is implemented, and none of it is in the
draft 1.2 contract. Draft 1.2 implements §5.4 (b) and (c) only: file metadata
and the klog relay (nova-sdk: docs/PROTOCOL.md §10, "draft, not released,
needs hardware test"). Two details differ from §5.4 (b): `files.roots_changed`
comes from polling `lstat` (a USB root counts as mounted when its device
differs from its parent's) instead of `getmntinfo`, and the console roots are
`/mnt/usb0..7` only, pending open question 8. §5.4 (a) is not implemented, so
`READ_KERNEL_LOG` is privileged and never granted on a console.

#### 5.10.1 File bytes (`files.read`, open question 6)

**Transfer mechanism.** Three options. The Bridge today carries no binary data
and refuses messages over 256 KiB (nova-sdk: docs/PROTOCOL.md:23, :38).

| Option | How | For | Against |
|---|---|---|---|
| A. Bounded chunks on the Bridge (recommended first) | `files.read {root, path, offset, length}` → `{data: <base64>, eof, file: {size, mtime, ino_tag}}`, `length` ≤ 128 KiB (about 171 KiB as base64, under the 256 KiB limit with the envelope) | Same login, per-request MAC, scope check, rate limit and logs as every other method; no new listener; the path rules and checks of nova-sdk PROTOCOL.md §10.1 apply unchanged | Needs an amendment to PROTOCOL.md §1 (binary data as bounded base64 chunks); slow: at the 20 requests/s limit about 2.5 MiB/s, so it suits documents, logs and saves, not large media; base64 and HMAC cost console CPU |
| B. Ticketed one-shot HTTP download on the Bridge port | `files.openRead {root, path}` → `{ticket, size}`; then `GET /nova/v1/transfer/<ticket>` streams the bytes (with `Range`) | Full LAN speed; resumable | A second request surface with no per-message MAC; the ticket is a bearer token in cleartext on the LAN (no TLS in v1); needs its own limits (one transfer per device, ticket single-use, bound to the session and the client address, 60 s life) |
| C. Console-side copies only | `files.copy` between roots as a Job (§5.7) | No bytes on the Bridge at all | Does not let an app show or save a file on the PC |

Recommendation: A, measured on hardware before B is considered. B only if a
use case needs large files, as an additive capability (`files.download`).

**Consistency.** Every chunk answer carries the file's size, mtime and an
opaque tag of its device and inode. If any changes between chunks, the read
fails with `CONFLICT` and the client starts again. The file is opened with
`O_NOFOLLOW` after the same component-by-component check as nova-sdk PROTOCOL.md §10.1, and the
open descriptor is compared (device, inode) with the checked entry, as
`files.list` already does.

**Scope.** Either reuse `READ_FILES` (opt-in, roots chosen by the maintainer:
USB drives only today) or add `READ_FILE_BYTES`, so a client can see names
without content. Maintainer decision D2.

**Threats.**
- Content crosses the LAN in cleartext (no TLS in v1), so anyone on the path
  can read it. It is the user's own data on a drive the user inserted; the
  limitation must be written next to the capability.
- A larger exfiltration surface if a paired device is compromised. Mitigated
  by the opt-in scope, revocation and the per-address and per-connection rate
  limits; there is no per-file confirmation.
- Denial of service: long reads hold a connection's request budget only; a
  chunk is bounded; reads run on the Bridge thread, so `length` stays small.
- Hidden areas and links: the same rules as metadata; nothing in NOVA's data
  directory, the kernel trees or the activators' folders can be read.

#### 5.10.2 Opaque save copies (§4.6 documented part only)

**What it is.** A byte-for-byte copy of one of the user's own save containers
(the image together with its sealed-key file on PS4-format saves), still
encrypted, made and put back **on the same console only**. NOVA never mounts,
decrypts, edits or re-signs a save, never opens the sealed-key file's content,
and never moves a save to another account or console (§6).

**Transfer mechanism.** No save bytes on the Bridge. Each operation is a Job
on the console:

- `saves.list {cursor?, limit?}` → page of `{save_id, title_id, name?, size,
  mtime, format: ps4|ps5}` for the foreground user only. `save_id` is an opaque
  handle (an HMAC of the container's path under a NOVA-local key), so no user
  id or path reaches a client.
- `saves.copy {save_id}` → Job. Copies the container into a NOVA-owned folder
  on an allow-listed root (proposed: `NOVA/saves/<copy_id>/` on a USB root),
  with a manifest `{copy_id, title_id, format, sizes, sha256 of each file,
  nova_instance}`. `nova_instance` is a random value NOVA creates on first run
  in its data directory: it is not a console identifier and never leaves the
  console. Refused when the image has no matching key file.
- `saves.copies {cursor?, limit?}` → page of copies whose `nova_instance` is
  this NOVA's.
- `saves.restore {copy_id}` → Job. Refused while the title runs, when the
  copy's `nova_instance` or user differs, when a hash does not match, or when
  the target already changed since the copy was made unless the client
  passes `overwrite: true`. Before writing, the current container is copied
  aside so a failed restore can be undone.

Same console only, honestly stated: the sealed key already ties a container to
its console, and `nova_instance` refuses copies made by another NOVA. It is not
a hardware binding: reinstalling NOVA with a fresh data directory loses it, and
the copies then cannot be restored through NOVA. The copy folder is hidden from
`files.*` (like NOVA's data directory), so copies are not served to clients;
a user can still take the USB drive to a PC.

**Scope.** Its own scopes, as the maintainer asked: `READ_SAVES` (`saves.list`,
`saves.copies`) and `MANAGE_SAVES` (`saves.copy`, `saves.restore`). Both
privileged: never in a default, granted only with the console-side approval at
pairing (§5.4 (a)).

**Confirmation route.** Every `saves.copy` and `saves.restore` needs a
per-operation confirmation through §5.4 (a): the Job waits in `queued` with
`phase: "awaiting_confirmation"`, the console shows a toast with the action,
the title and a fresh code, and the same device sends `jobs.confirm {job_id,
code}`; three wrong codes or 120 s cancel it. **Until (a) passes its hardware
test, both scopes are never granted on a console** and the capabilities stay
unsupported there, exactly as `READ_KERNEL_LOG` is today; the host simulator
can exercise the flow with its simulated approver.

**Prerequisites that this proposal does not settle.**
- The header rule: the foreground user (`sceUserServiceGetForegroundUser`) and
  the running title (`sceKernelGetAppInfo`, sample-declared;
  `sceSystemServiceGetAppIdOfRunningBigApp` on PS5) are not declared in the
  SDK headers. Each would be a per-function exception candidate with the
  evidence of §4.6. Without them NOVA cannot restrict listing to the
  foreground user nor refuse a restore while the title runs, so the
  capability must stay unsupported.
- The storage rule (NOVA-HEN: docs/ARCHITECTURE.md:105, open question 7):
  `saves.copy` writes to a root and `saves.restore` writes into /user/home.
- Whether /user/home is visible and writable under the rights the activator
  gives the payload (§4.6 limitation 5); NOVA will not widen its rights.

**Threats.**
- A paired device restores an old copy over newer progress: per-operation
  on-screen confirmation, the overwrite flag and the copy-aside step.
- A copy from another console or user: refused (`nova_instance`, user check,
  hashes); it would not decrypt anyway.
- Save database inconsistency after a raw restore (§4.6 limitation 6): unknown
  until tested; the capability limitation must say so.
- The confirmation code is visible to anyone who sees the screen or a Remote
  Play stream (§5.4 (a) risks).
- A hostile container name or title id: names are display-cleaned (§4.2) and
  never used to build paths; paths come from the scan, not from the client.
- Key material: the sealed-key file is copied as opaque bytes and never
  parsed. Whether copying it at all is acceptable under the red line (§6) is a
  maintainer decision (D6).

#### 5.10.3 Maintainer decisions

- **D1.** Transfer of file bytes: A (bounded base64 chunks, amend PROTOCOL.md
  §1), B (ticketed HTTP download), or C only.
- **D2.** Bytes under `READ_FILES`, or a separate `READ_FILE_BYTES`.
- **D3.** Maximum chunk size (proposed 128 KiB) and whether reads count
  against the normal 20 requests/s limit.
- **D4.** Where save copies live: a NOVA folder on a USB root (proposed), or
  inside /data/nova (then the storage rule stays, but console space is used).
- **D5.** The per-function exceptions saves need (foreground user, running
  title), or keep saves unsupported.
- **D6.** Whether copying the sealed-key file as opaque bytes is within the red
  line.
- **D7.** Whether save copies may ever be served to a client (they are not in
  this proposal), and whether a copy made before a NOVA reinstall should stay
  restorable (it is not in this proposal).
- **D8.** Confirmation by on-screen code (§5.4 (a), open question 4) as the only
  route for `MANAGE_SAVES`; nothing ships on a console before it passes the
  hardware test.

## 6. Red line

Each C item below, with its blocker in one sentence. **If C is the only way to deliver a capability, that capability stays out of the project.**

- **rpStreamable, PS4:** v0.9 exports no getter for per-screen streamability and has no Remote Play stub, so the state could only be read from another process's private memory.
- **rpStreamable, PS5:** v0.50 exports only setters for the prohibition state, so reading it means private cross-process access to the Remote Play service.
- **BGFT on PS4 and PS5** (URL install by download task; system-side cancel, pause and resume on PS4): neither pinned SDK stubs BGFT, so NOVA would resolve those functions itself, which is private, undocumented API.
- **Run-time resolution of unstubbed libraries** (`dlopen`/`dlsym` of libSceBgft, libSceSaveData, libSceRemoteplay on PS4): the SDK documents that mechanism only for libSceRandom.
- **`sceAppInstUtilGetContentIdFromPkg` on PS5:** not exported by v0.50, so using it would be private API.
- **libSceSaveData (`sceSaveDataMount`, `sceSaveDataDirNameSearch`, ...):** stubbed only in an unpinned source, never in the pinned SDKs.
- **Changing NOVA's own process credentials, jail or root view** (the declared `kernel_set_ucred_*` and `kernel_set_proc_rootdir`): that is privilege escalation, which NOVA's threat model excludes (NOVA-HEN: docs/SECURITY_THREAT_MODEL.md:12-17). If install or uninstall turn out to need it, they are out.
- **Installer, ShellCore or kernel patches, and fPKG acceptance:** these belong to the activation engine.
- **ShellUI injection or hooks** (the system's patch-uninstall screen, the debug save menu, registry hooks): activator machinery.
- **Decrypting a save outside the system, editing and re-signing it, or moving it to another account or console:** these depend on console keys.
- **Mounting a save through the exported `sceFsMountSaveData` or `sceFsTransactionSaveData*`:** not C by the export rule. It is kept out because no source documents the parameters and the only reference says it needs a privileged flow. It would rest on reverse-engineered parameters, which is the maintainer's call; this study recommends against it.
- **Reading the kernel message buffer from kernel memory** (kernel copy-out or debugger helpers): kernel memory access, which NOVA does not use (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:86).
- **SELF or executable decryption** (as an activator's FTP offers): depends on console keys.
- **Remote Play enabling and screenshot-restriction overrides:** activator features.

Never called, although exported, because they change console state outside NOVA's purpose: the Remote Play prohibition setters, `sceRemoteplayServerLock`, `sceShellCoreUtilSetRemotePlayStatus`, `sceUserServiceSetIsRemotePlayAllowed`, and the HDCP controls in libSceVideoOut.

## 7. Effects on the apps

- **Today.** NovaProvider reports install, uninstall, installQueue, restMode, klog, saves, files and notify as `unsupported` (nova-sdk: docs/PROVIDER.md:129). The apps keep their current paths: the activator's installer for installs, and Remote Play for wake and rest (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:57-62).
- **install and uninstall.** NovaProvider takes them over only once they ship (v1.3 and v1.4) and pass the maintainer's hardware tests, per console. A console that has not passed keeps the activator's installer.
  - ConsoleProvider's install means "a package from an http(s) URL" (PROVIDER.md:42). On PS4, NOVA has to download and stage the package first, so it needs free space for both copies. On PS5 the URL goes straight to the installer.
  - If the hardware tests show that the installer refuses NOVA's rights, NovaProvider keeps reporting `unsupported` on that console.
- **installQueue.** On PS4, `cancelInstall` works only before hand-off; after that, NovaProvider gets `CONFLICT` and must show it as "cannot cancel now".
- **restMode.** `enterRestMode` maps to `power.enterRest` after console confirmation. `powerChanged` is only what NOVA observes, and a rest event may not reach the app before the console sleeps.
- **klog.** `readKlog` maps to `klog.read` (a relay). The apps can keep reading the activator's klog service directly, and nothing changes for them if they do.
- **files.** `listFiles(path)` must be mapped by NovaProvider to a root id plus a relative path. NOVA never accepts arbitrary paths (nova-sdk: docs/PROTOCOL.md:323).
- **saves.** ConsoleProvider asks for file-level access inside a save (`listSaveFiles`, `readSaveFile`, `writeSaveFile`, PROVIDER.md:49), and NOVA cannot offer that. Either the interface gains container-level operations (list, backup, restore), or `saves` stays `unsupported` for NOVA. This is the maintainer's decision.
- **notify.** `notify(message)` maps to `console.notify` from v1.1.
- **Remote Play "screen streamable".** C on both consoles, so it does not become a Bridge event. NovaProvider answers `notSupported` for `streamableChanged` (PROVIDER.md:110-113), and **OrbisLink's frame-observation fix stands**. Remote Play never depends on the Bridge (NOVA-HEN: docs/ECOSYSTEM.md:42).

## 8. Open questions for the maintainer

1. **API rule.** Keep "declared in a public SDK header" (NOVA-HEN: docs/COMPATIBILITY_MATRIX.md:103-104), or adopt this study's rule: header-declared or stub-exported, with A when an SDK sample declares the prototype and B when only references do? Without the change, only files, klog and save-container copies can proceed. Even notify is declared only in samples.
2. **Rights.** Under the rights current loaders give payloads (GoldHEN, nexHEN, etaHEN, elfldr), does the system installer accept `sceAppInstUtilAppInstallPkg` (PS4) and `sceAppInstUtilInstallByPackage` (PS5), and the uninstall and cancel calls? If not, these become C for NOVA. Only hardware can answer.
3. **Clean-room prototypes.** May NOVA write its own declarations for the installer structures without relying on GPL headers? Who reviews them?
4. **Approval route.** Is "approval by a code shown on the TV" acceptable, at pairing and per operation (§5.4a)? The code is visible to Remote Play viewers and broadcasts, and a suppressed toast blocks approval. The undocumented dialog exports (`sceSystemModalDialogOpen`, `sceImeDialogInit`, `sceShellCoreUtilShowErrorDialog`, `sceApplicationSpawnCommonDialog`) are not recommended.
5. **Notification behaviour.** Do toasts persist in the notification list (PS4, plain toast: no, in one run; PS5: `isLogged` is inferred from a parameter name only)? Do they show during games or with notifications silenced? Should the pairing code use the plain path only?
6. **Bytes on the Bridge.** For `files.read` and `files.write`: amend §1 (nova-sdk: docs/PROTOCOL.md:23, :38) for bounded chunks, use a separate transport, or allow only server-side copies?
7. **Storage rule.** NOVA-HEN: docs/ARCHITECTURE.md:105 keeps all writes in /data/nova. Allow writes to allow-listed roots for file writes and save restores? What is the size limit for staged packages?
8. **Roots.** Which roots (/data minus exclusions, /user/data, /mnt/usb0-7, /mnt/ext0-1), and which are writable?
9. **Uninstall ownership.** NOVA-installed titles only, or any title the user picks?
10. **installQueue on PS4.** Should `jobs.cancel` after hand-off answer `CONFLICT` (proposed), or "stop watching"? Should the queue list system installs that NOVA did not start (read-only)?
11. **Rest mode.** Which `sceSystemStateMgrEnterStandby` prototype is right: void, or int (0)? Is "setting + state + NOVA busy" an acceptable "can it rest"? Does NOVA survive rest, and must it rebind after wake?
12. **klog.** Relay only (recommended), or also a direct `/dev/klog` reader? Does PS4's device refuse a second open or split the data? Is any backlog readable (`sysctlbyname` is declared, but no source uses it for this)? What redaction applies?
13. **saves contract.** Change ConsoleProvider's `saves` to container-level operations, or leave `saves` unsupported for NOVA? How does a user id map to the /user/home/<hex> directory? Is the save database left consistent after a raw restore?
14. **PS5 formats.** Should NOVA accept PS4-format pkgs on PS5?
15. **SDK pin.** The unpinned ps-payload-sdk source adds BGFT (PS4), libSceSaveData and PS4 libSceRemoteplay stubs. Moving the pin would need a fresh assessment, and those stubs still come without prototypes.
16. **Notification deep link (PS5).** Could the SDK-documented notification deep link (ps5-payload-sdk v0.50: samples/notify/main.c:53) hand the user to the system's own uninstall screen as a consent path? Unverified; the URI is known only from ShellUI-resident references.
17. **Remote Play proxy.** Is a weaker `remoteplay.status` proxy wanted at all? This study recommends against it.
