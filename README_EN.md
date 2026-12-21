[简体中文](README.md) · [English](README_EN.md)

# JiangHuWorld · LeviLamina

**A martial-arts-inspired world for long-term Minecraft Bedrock survival.**

JiangHuWorld builds on vanilla exploration, construction, and survival, with a bank, homes, commissions, friendships, and boss encounters. The goal is a persistent world where players can earn, trade, build, and travel together at their own pace.

This repository contains the native **C++20 server plugin and SDK for LeviLamina**. It does not provide a public server to join, a world download, or a complete dedicated-server installation.

[Issues](https://github.com/JiangHanAi/JiangHuWorld-LeviLamina/issues) · [Project board](https://github.com/users/JiangHanAi/projects/1) · [Milestones](https://github.com/JiangHanAi/JiangHuWorld-LeviLamina/milestones) · [Contributing](CONTRIBUTING.md) · [AI workflow](AGENTS.md)

New builds use the JiangHuWorld prefix for all nine DLLs. Use `/jianghu`; `/eternal` is a compatibility alias. The original Alpha module paths resolve to the renamed DLLs when present. Module IDs, saved data and ABI names are unchanged. Stop and back up the server before upgrading; do not mix DLLs from different releases.

## Testing all eight modules

<!-- eternal:generated -->

Windows x64 · BDS **1.26.60.6** · LeviLamina **26.60.14** · Bedrock client **1.26.60.5**

<!-- /eternal:generated -->

Choose the target commit in [Windows builds](https://github.com/JiangHanAi/JiangHuWorld-LeviLamina/actions/workflows/build.yml). For the eight-module test, download **`JiangHuWorld-isolated-windows-x64`** and follow the [isolated setup guide](docs/ISOLATED_QUICKSTART.md). The standard `JiangHuWorld-windows-x64` package enables only Core by default. Keep the two sets of DLLs separate.

New builds use `plugins/JiangHuWorld`. Windows build 58 uses `plugins/Eternal`. Follow the instructions and scripts bundled with that build in its own test instance. Do not rename or mix the files.

This is an alpha build. Use a disposable instance separate from any 26.51 world. Check the [test report](TEST_REPORT.md) for the exact revision. Server restarts, two authenticated clients and persistence still require validation on that artifact.

[Status](CURRENT_STATUS.md) · [Next steps](TODO.md) · [Build guide](BUILD.md) · [Dependencies](DEPENDENCY.md) · [Changes](CHANGELOG.md)

## What to test

| Module | Implemented paths | Acceptance focus |
|---|---|---|
| Core | Authenticated sessions, roles, ledgers, receipts and event delivery | Identity changes, replay and balance reconciliation |
| Commerce | Banking, gifts, acquisition and consignment. Transfer confirmation rechecks recipient and fees | Prices and recipes, full inventories, disconnects and restart recovery |
| Life | Onboarding, daily and make-up check-ins, friendships, streaks and commission progress | Saved XP and inventory, duplicate claims and service-day boundaries |
| World | Land, travel, duels and selected piston and hopper protections. Isolated recovery checks the original item and entity before restoring the remaining protection time | Chunk reload, despawn, changed stacks, automatic transfers and settlement |
| Content | Versioned notices, guides, NPCs and commissions. Rewards follow the published version | Progress sources, period changes and actual delivery |
| Management | Warnings, appeals, approvals and audit. Maintenance admission checks both the allowlist and current Core roles | Revocation before login, enforcement and receipts |
| Presentation | Mobile menus, HUD, titles and poems. Fenghua reduces particle traffic below 18 TPS and stops below 16 TPS | Mobile display, resource packs, server title and restoration |
| Encounters | Boss spawning, damage attribution, reward review and an optional low-health counterattack phase | Two-player kills, warning timing, restart and duplicate payout prevention |

Some features require separate authorization and world markers. See [integration notes](docs/FUNCTIONAL_INTEGRATION.md), [remaining work](docs/RELEASE_CLOSURE.md) and [server evidence](docs/ISOLATED_RELEASE_EVIDENCE.md).

## Architecture

LeviLamina loads `JiangHuWorldHost.dll` as the entry point for `JiangHuWorld`. The Host loads `modules/JiangHuWorldCore.dll` for the core module. The Host handles engine events, native integration and internal module lifecycles. Eight internal DLLs communicate through the versioned JiangHuWorld SDK C ABI. They own their respective data. Coin, XP and physical items are reconciled against the original orders, receipts and saved-world evidence.

[Architecture](ARCHITECTURE.md) · [API](API.md) · [ABI](ABI.md) · [SDK](sdk/JiangHuWorldSDK/README.md) · [Databases](DATABASE.md) · [Handoff](docs/HANDOFF.md)

## Contributing and licensing

Include the branch, commit SHA, environment, and observed behavior in reports. Do not post real player information, saves, credentials, or production configuration. See [contributing](CONTRIBUTING.md) and [security reporting](SECURITY.md).

Original code is [MIT licensed](LICENSE). Upstream components keep their own licenses, listed in [third-party notices](THIRD_PARTY_NOTICES.md). This repository does not distribute BDS, LeviLamina binaries, Microsoft tooling, or vanilla game assets. JiangHuWorld is not affiliated with Mojang, Microsoft, or upstream LeviLamina.
