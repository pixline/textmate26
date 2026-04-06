# TextMate Preservation Track — Simplified (arm64-only)

## Design Decision: Apple Silicon Only

Dropping Intel (x86_64) and the universal binary is the single highest-leverage simplification available. Here's what it eliminates:

**In the build system (`local-orig.rave`):** The `arch "arm64" "x86_64"` block causes rave to compile every source file twice, link twice, and lipo the results. Removing x86_64 cuts compile time roughly in half and eliminates a class of "works on one arch" bugs. The `arch` directive disappears entirely — rave just builds natively for the host.

**In the source:** There is zero architecture-conditional code (`__x86_64__`, `__aarch64__`, etc.) anywhere in the 92k-line codebase. The universal binary was purely a build-system concern. No source changes needed.

**In dependencies:** Cap'n Proto, Boost, and sparsehash all need to be available for the target architecture. With universal builds, Homebrew must provide fat libraries or you need per-arch sysroots (the `local-orig.rave` shows Allan used Nix for this: `${HOME}/.nix-profile/sdk/${arch}/lib`). Single-arch means plain `brew install` works.

---

## Already Done

- **configure script**: Auto-detects Homebrew prefix via `brew --prefix` (arm64: `/opt/homebrew`, Intel: `/usr/local`). No more hardcoded `/usr/local`.
- **Ruby shebangs**: All 9 build scripts now use `#!/usr/bin/env ruby` instead of hardcoded Apple system Ruby path.
- **sparsehash removed**: `google::dense_hash_map` replaced with `std::unordered_map` in `theme.h`/`theme.cc`. Removed from `configure`, CI workflow, and README.

---

## The Simplified Plan

With arm64-only and a minimum target of **macOS 14 (Sonoma)**, the plan collapses to four concrete steps.

### Step 1: Platform Baseline (half a day)

Change one line in `default.rave`:

```
set APP_MIN_OS "14.0"
```

(Currently set to `"10.12"`. The variable is referenced in 3 other lines via `${APP_MIN_OS}` — those don't need editing.)

Remove `arch "arm64" "x86_64"` from `local-orig.rave` (or don't create a local.rave with arch at all — the default is native single-arch).

**Cascading deletions this enables:**

| Delete | Why |
|---|---|
| `Shared/include/oak/sdk-compat.h` (53 lines) | All polyfills for 10.13/10.14/11.0 APIs are now unconditionally available. |
| 30 `@available(macos 10.x/11.0, *)` checks across 23 files | The `else` branches are dead code. Flatten each to the unconditional path. |
| `Shared/include/oak/compat.h` — `Gestalt()` wrapper | Replace `os_major()`/`os_minor()`/`os_patch()` with `NSProcessInfo.operatingSystemVersion`. Two call sites (`path_info.cc:40`, `user_agent.cc:33`), no behavioral change. |
| 8 uses of `NSFilenamesPboardType` | **Not a drop-in replacement** — see caveat below. |
| `Shared/include/oak/compat.h` — `AuthorizationExecuteWithPrivileges()` wrapper | Two direct call sites. See Step 3. |

**Caveat: `NSFilenamesPboardType` → `NSPasteboardTypeFileURL` requires semantic conversion.** The old API provides file paths as `NSString` arrays; the new API provides `NSURL` objects. At least 3 of the 8 call sites pass pasteboard data directly into C++ code expecting string paths (e.g. `path::device(draggedPath.fileSystemRepresentation)` in `FileBrowserViewController.mm:2245`, path iteration in `OakTextView.mm:3847`). Each site needs URL-to-path conversion via `.path` and careful testing of drag-and-drop behavior. This is a careful migration, not find-and-replace.

The `@available` cleanup and `sdk-compat.h` deletion are mechanical. The `NSFilenamesPboardType` migration needs per-site attention.

### Step 2: Drop sparsehash (DONE), keep Boost as Homebrew dep

**sparsehash → `std::unordered_map`:** Done. One file (`Frameworks/theme/src/theme.h`), plus build config cleanup.

**Boost — keep as Homebrew dependency.** The original plan proposed vendoring `boost/crc.hpp` and `boost/variant.hpp` with their transitive includes. In practice, `boost/variant.hpp` transitively pulls in ~640 header files (most of Boost.MPL, Boost.TypeTraits, Boost.Preprocessor). Vendoring 640 files is worse than one `brew install boost`. Boost stays as a Homebrew dependency.

After this step, the external dependency list shrinks from 6 to 5:

| Before | After |
|---|---|
| boost | boost |
| capnp | capnp |
| google-sparsehash | *(removed)* |
| multimarkdown | multimarkdown |
| ninja | ninja |
| ragel | ragel |

### Step 3: Fix `AuthorizationExecuteWithPrivileges()` (3–5 days)

> **Risk: HIGH.** The original plan estimated 1–2 days / medium risk based on the assumption that `SMAppService.daemon(plistName:)` is a drop-in replacement. It is not. This step needs a different approach or must be broken into smaller, independently shippable pieces.

**The problem:** `oak::execute_with_privileges()` is called in two places:
1. `TerminalPreferences.mm` — `run_auth_command()` for `mate` CLI installation (mkdir, cp, rm to privileged paths)
2. `authorization/server.cc` — `install_auth_tool()` to bootstrap the PrivilegedTool daemon

**Part A: `mate` CLI installation — feasible, ~1 day**

Change the default install path from `/usr/local/bin/mate` to `~/.local/bin/mate`. For user-writable paths, the existing non-privileged code path already works — `cp_path()` calls `copyfile()` directly when `cp_requires_admin()` returns false.

For users who explicitly choose `/usr/local/bin`: the plan suggested "fall back to the already-running PrivilegedTool via its Unix socket" but **no such code exists in TerminalPreferences.mm today**. This would be new development: calling the PrivilegedTool's socket protocol to copy files. Alternatively, simply require the user to have write access to their chosen path, or use `NSWorkspace.requestAuthorization(to:)` (macOS 14+) for a more modern privilege escalation.

After this, `run_auth_command()` and its 3 call sites in TerminalPreferences.mm can be deleted.

**Part B: PrivilegedTool bootstrap — complex, 2–4 days, needs design**

The original plan suggested `SMAppService.daemon(plistName:)` but this has hard requirements that don't match the current architecture:

| SMAppService requirement | Current TextMate behavior |
|---|---|
| Plist must be embedded at `Contents/Library/LaunchDaemons/` at build time | Plist is generated dynamically at runtime (`install.cc:7-37`) |
| App must be in `/Applications/` (or notarized) | Works from any location including build directory |
| User approves daemon in System Settings → Login Items | Single privilege escalation dialog via `AuthorizationExecuteWithPrivileges` |
| Framework manages daemon lifecycle | TextMate manages via `launchctl load/unload` directly |

The `install_auth_tool()` function does far more than one API call. The PrivilegedTool's `--install` flag triggers: binary copy to `/Library/PrivilegedHelperTools/`, `chown` to root, plist write to `/Library/LaunchDaemons/`, `launchctl load`, and `AuthorizationRightSet()` for the authorization policy.

**Alternative approaches to investigate:**
1. **`SMJobBless()`** — the older (but still supported) API for installing privileged helpers. Closer to the current model but also requires embedded plist and code signing entitlements.
2. **Keep `AuthorizationExecuteWithPrivileges()` with a runtime check** — it's deprecated but still functional on macOS 15. Gate it behind `@available` so a future replacement can be slotted in without blocking the rest of the preservation work.
3. **Ship the PrivilegedTool as a standalone installer** — separate the daemon installation from the app, using a PKG installer or a shell script that the user runs with `sudo`.

This part needs a design decision before implementation.

### Step 4: CI + README (half a day)

**`.github/workflows/build.yml`:**
```yaml
name: CI
on: [push, pull_request]
jobs:
  build:
    runs-on: macos-15
    steps:
    - uses: actions/checkout@v4
      with:
        submodules: recursive
    - name: Setup
      run: brew install boost capnp multimarkdown ninja ragel
    - name: Configure
      run: ./configure
    - name: Build
      run: ninja TextMate
    - name: Test
      run: ninja run_tests
```

**Delete:** `.travis.yml`

**README.md fixes:**
- Remove Freenode IRC reference (defunct since 2021)
- Update dependency list (5 deps: boost, capnp, multimarkdown, ninja, ragel)
- Add build status badge
- Note: "Requires Apple Silicon Mac running macOS 14 or later"
- Acknowledge maintenance status honestly

---

## What's NOT in this plan

| Deliberately excluded | Why |
|---|---|
| CMake migration | The rave build system works. Document it instead of replacing it. A `BUILDING.md` explaining the rave DSL costs 2 hours and delivers 80% of the contributor-experience value of a full CMake port. |
| `boost::variant` → `std::variant` | Boost stays as a Homebrew dep. The migration is high-risk, touches 34 files, and delivers zero user-visible benefit. |
| Boost vendoring | `boost/variant.hpp` transitively requires ~640 headers (MPL, TypeTraits, Preprocessor). Vendoring that blob is worse than `brew install boost`. |
| Cap'n Proto removal | It's stable, isolated to 5 files, and removing it means designing a new cache format. Not worth the risk. |
| Ragel removal | One `.rl` file. The generated parser works. Don't touch it. |
| Tree-sitter / LSP / Swift migration | These are the "progressive rewrite" track, not preservation. |
| Intel Mac support | By decision. The last Intel Mac was sold in 2020. |

---

## Total Effort

| Step | Time | Risk |
|---|---|---|
| 1. Platform baseline + dead code cleanup | 4–6 hours | Low (mechanical, except NSFilenamesPboardType) |
| 2. Drop sparsehash | **DONE** | — |
| 3a. Fix `mate` CLI install path | 1 day | Low |
| 3b. Fix PrivilegedTool bootstrap | 2–4 days | **High** (needs design decision) |
| 4. CI + README | 2–3 hours | None |

**Total: ~4–6 days of focused work**, up from the original ~3 day estimate. The increase is almost entirely in Step 3b, which was underestimated.

The result is a TextMate that builds cleanly on current macOS with 5 external dependencies, no deprecated API usage (except possibly `AuthorizationExecuteWithPrivileges` if the pragmatic "keep it for now" option is chosen for 3b), no SDK compatibility shims, no universal binary overhead, and a CI pipeline that actually runs.
