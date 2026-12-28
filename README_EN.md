[简体中文](README.md) · [English](README_EN.md)

# EternalWorld · LeviLamina

**A martial-arts-inspired world for long-term Minecraft Bedrock survival.**

EternalWorld builds on vanilla exploration, construction, and survival, with a bank, homes, commissions, friendships, and boss encounters. The goal is a persistent world where players can earn, trade, build, and travel together at their own pace.

This repository contains the native **C++20 server plugin and SDK for LeviLamina**. It does not provide a public server to join, a world download, or a complete dedicated-server installation.

[Issues](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues) · [Project board](https://github.com/users/JiangHanAi/projects/1) · [Milestones](https://github.com/JiangHanAi/EternalWorld-LeviLamina/milestones) · [Contributing](CONTRIBUTING.md) · [AI workflow](AGENTS.md)

## Install and verify the plugin

**Start with the [server-owner quickstart (Chinese)](docs/SERVER_QUICKSTART.md)** for downloads, the exact folder layout and troubleshooting. If you already have a compatible server: stop it, put the complete plugin folder in `mods/`, copy its own `config/modules.example.json` to `config/modules.json`, then start the server and run `ll list`, `ecore selfcheck` and `eternal status` in the server console.

<!-- eternal:generated -->

Windows x64 · BDS **1.26.60.6** · LeviLamina **26.60.14** · Bedrock client **1.26.60.5**

<!-- /eternal:generated -->

- **Latest public prerelease:** [EternalWorld v0.1.0-alpha.2](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.2) ([Windows #83](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52354550442), source `8836ad9`). [Download the complete standard ZIP](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/download/v0.1.0-alpha.2/EternalWorld-8836ad9b857b7b93c2e71a87a542350363285f94-windows-x64.zip) · [SHA-256](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/download/v0.1.0-alpha.2/EternalWorld-8836ad9b857b7b93c2e71a87a542350363285f94-windows-x64.zip.sha256). Use the `Eternal` folder. [Historical Alpha #74](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1-build.74) and [historical Alpha 1](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1) remain available; do not mix them.
- **Single package (v0.1.0-alpha.2):** each successful [Windows build](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/workflows/build.yml) supplies one `EternalWorld-windows-x64` download with the complete production ZIP, its SHA-256, and classified test evidence. All eight modules plus Host are included; validation binaries and separate isolation fixtures are not distributed.
- **Core playability source:** [PR #29](https://github.com/JiangHanAi/EternalWorld-LeviLamina/pull/29) is on main, with the same Git file tree as passing [Windows #76](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684). See the [test report](TEST_REPORT.md) for historical evidence; production permissions remain disabled by default.
- **Gameplay testing:** the standard package enables Core only. Configure other modules in a separate test world; developer-only validation fixtures can be generated locally using the [internal test guide](docs/ISOLATED_QUICKSTART.md). Two real BDS lifecycle runs and one authenticated PC player's sign-in save/reload observations passed; final settlement, the remaining reward paths, Android and multiplayer still require acceptance.

- **Player clock and newcomer journey:** the single package has an opt-in offline clock preset; configured modules can link the handbook, check-in, open free travel station and first active commission. See the [server-owner guide](docs/SERVER_QUICKSTART.md) and [latest build evidence](TEST_REPORT.md). The preset does not grant rewards or activate the other six modules.
- **Optional server-owner tools for new builds:** the [health, backup and recovery guide (Chinese)](docs/OWNER_READINESS.md) links to the optional tool for read-only configuration checks, offline snapshots and recovery drills in a new directory. Standard installation does not require Python.

[Status](CURRENT_STATUS.md) · [Build and package](BUILD.md) · [Dependencies](DEPENDENCY.md) · [Changes](CHANGELOG.md)

## What to test

**Core playability (main, December 28, 2026):** the player clock or `/eternalmenu` now links the original newcomer package (300 liang, account-bound electronic handbook and four ordinary items), daily and make-up check-ins, 3/7/15-day streaks, and published commission reward requests and recovery. Each action follows the original receipt; uncertain outcomes never trigger an automatic second payout. The 30-day signed book is policy-only. Saved-world evidence still requires independent owner review. Asset delivery remains restricted to explicitly authorized isolated worlds.

| Module | Implemented paths | Acceptance focus |
|---|---|---|
| Core | Authenticated sessions, roles, ledgers, receipts and event delivery | Identity changes, replay and balance reconciliation |
| Commerce | Banking, gifts, acquisition and consignment. Transfer confirmation rechecks recipient and fees | Prices and recipes, full inventories, disconnects and restart recovery |
| Life | Newcomer package, daily and make-up check-ins, friendships, 3/7/15-day streaks and commission progress | Saved XP and inventory, duplicate claims and service-day boundaries |
| World | Land, travel, duels and selected piston and hopper protections. Isolated recovery checks the original item and entity before restoring the remaining protection time | Chunk reload, despawn, changed stacks, automatic transfers and settlement |
| Content | Versioned notices, guides, NPCs and commissions. Reward requests and recovery follow the original published version | Progress sources, period changes and actual delivery |
| Management | Warnings, appeals, approvals and audit. Maintenance admission checks both the allowlist and current Core roles | Revocation before login, enforcement and receipts |
| Presentation | Mobile menus, HUD, titles and poems. Fenghua reduces particle traffic below 18 TPS and stops below 16 TPS | Mobile display, resource packs, server title and restoration |
| Encounters | Boss spawning, damage attribution, reward review and an optional low-health counterattack phase | Two-player kills, warning timing, restart and duplicate payout prevention |

Some features require separate authorization and world markers. See [integration notes](docs/FUNCTIONAL_INTEGRATION.md), [remaining work](docs/RELEASE_CLOSURE.md) and [server evidence](docs/ISOLATED_RELEASE_EVIDENCE.md).

## Architecture

LeviLamina loads `EternalHost.dll` as the entry point for `Eternal`. The Host loads `modules/EternalCore.dll` for the core module. The Host handles engine events, native integration and internal module lifecycles. Eight internal DLLs communicate through the versioned EternalSDK C ABI. They own their respective data. Coin, XP and physical items are reconciled against the original orders, receipts and saved-world evidence.

[Architecture](ARCHITECTURE.md) · [API](API.md) · [ABI](ABI.md) · [SDK](sdk/EternalSDK/README.md) · [Databases](DATABASE.md) · [Handoff](docs/HANDOFF.md)

## Contributing and licensing

Include the branch, commit SHA, environment, and observed behavior in reports. Do not post real player information, saves, credentials, or production configuration. See [contributing](CONTRIBUTING.md) and [security reporting](SECURITY.md).

Original code is [MIT licensed](LICENSE). Upstream components keep their own licenses, listed in [third-party notices](THIRD_PARTY_NOTICES.md). This repository does not distribute BDS, LeviLamina binaries, Microsoft tooling, or vanilla game assets. EternalWorld is not affiliated with Mojang, Microsoft, or upstream LeviLamina.
