[简体中文](README.md) · [English](README_EN.md)

# EternalWorld · LeviLamina

**A martial-arts-inspired world for long-term Minecraft Bedrock survival.**

EternalWorld builds on vanilla exploration, construction, and survival, with a bank, homes, commissions, friendships, and boss encounters. The goal is a persistent world where players can earn, trade, build, and travel together at their own pace.

This repository contains the native **C++20 server plugin and SDK for LeviLamina**. It does not provide a public server to join, a world download, or a complete dedicated-server installation.

> **December 16, 2026 · Development snapshot**
>
> This page describes work on the [active development branch](https://github.com/JiangHanAi/EternalWorld-LeviLamina/tree/development/phase3-9-functional-20261216). This work has not been merged into the default branch or passed consolidated Windows, real-client, or launch acceptance. The sample configuration enables Core only. Gameplay features require their own permissions and isolated-world settings.

## Gameplay and implementation status

| Area | Current development source | Still open |
|---|---|---|
| **Banking and trade** | Private balances and ledgers, a wealth board, and confirmation that rechecks the online recipient and fee. Authorized isolated-world flows cover original gift records, verified stock acquisition, and a single seller return parcel for eligible expired listings. | Production pricing and recipe review, migration, and physical-item verification through full inventories, disconnects, and restarts. |
| **Daily check-ins and progression** | An ordinary check-in counts toward its original service day and streak only after coin, reputation, saved XP, and any required item are accounted for. An isolated observer counts positive XP from confirmed vanilla orb pickups. | Historical make-up check-ins can reconcile the original fee, reward components and completed day, but players cannot yet initiate payment. Milestone rewards and other XP sources are unfinished. |
| **Homes and travel** | Free entry points for the primary home and major landmarks. In an isolated world, a confirmed trip to a secondary private home reserves five liang and settles only on observed arrival. Some native interaction and terrain protection is in place. | Other paid travel, full death-item protection, and indirect interactions such as pistons. Isolated death return can reserve 150 liang for a confirmed original death in the current session and settle on observed arrival. |
| **Commissions and bosses** | The isolated flow can track verified hostile defeats, ripe wheat, and ground travel in the Overworld. The isolated iron-ore path counts only ore with observed native generation evidence. Authorized originals can reconcile commission coin, reputation and XP, or boss coin, reputation and eligible items. | Other commission sources, production bosses and skills, two-player attribution, and saved-world recovery. |
| **Administration and presentation** | Versioned notices, selected town NPC interfaces, a personal HUD, the reputation board, and honors backed by finalized check-ins or commissions. Isolated paid titles can be equipped from verified purchase receipts; reputation is an eligibility threshold, not a payment. Private validation policies can temporarily hold new outbound transfers or gift funding. | Real-client acceptance for paid titles, production cosmetics and maintenance admission, other moderation actions, and a verified independent second MOTD field on the pinned runtime. |

See [feature integration](https://github.com/JiangHanAi/EternalWorld-LeviLamina/blob/development/phase3-9-functional-20261216/docs/FUNCTIONAL_INTEGRATION.md) and [release closure](https://github.com/JiangHanAi/EternalWorld-LeviLamina/blob/development/phase3-9-functional-20261216/docs/RELEASE_CLOSURE.md) for detailed scope and unresolved requirements.

## Architecture

```text
Minecraft BDS + LeviLamina
└─ EternalHost.dll                 ← the only direct LeviLamina plugin
   ├─ EternalCore.dll              ← identity, permissions, assets, ledger, receipts
   ├─ EternalCommerce.dll          ← bank, gifts, market, acquisitions, consignments
   ├─ EternalLife.dll              ← check-ins, XP, friendships, commission progress
   ├─ EternalWorld.dll             ← land, homes, travel, protection, death records
   ├─ EternalContent.dll           ← notices, guides, events, commission definitions
   ├─ EternalManagement.dll        ← staff roles, cases, approvals, operations audit
   ├─ EternalPresentation.dll      ← menus, HUD, themes, poems, title display
   └─ EternalEncounters.dll        ← bosses, attribution, rewards
```

Host owns engine integration, module lifecycle, and service registration. The eight internal DLLs use EternalSDK's versioned C ABI and event bus. They do not share SQLite handles or read each other's private databases. Core owns player identity, permissions, and the wallet ledger. If a cross-module result is unknown, the original stays pending instead of issuing a second payment, delivery, or move.

[Architecture](ARCHITECTURE.md) · [API](API.md) · [ABI](ABI.md) · [SDK](sdk/EternalSDK/README.md) · [Module development](MODULE_DEVELOPMENT.md)

## Build and validate in isolation

1. Check the [build guide](BUILD.md) and [toolchain lock](tools/build-lock.json). The pinned target is **Windows x64 / BDS 1.26.51.1 / LeviLamina 26.51.6**, built with xmake and the locked LLVM toolchain.
2. Use the [Windows Actions artifact](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/workflows/build.yml) for the exact source commit and verify its SHA-256. A successful build from older source does not certify newer development work.
3. Start with the [sample module configuration](config/modules.example.json) in an isolated world. Provide your own verified operator identity and scoped private policies. Do not enable all modules by default or replace loaded DLLs.

The release gate separates **candidate build and suite results, the same artifact running on isolated BDS, and real-client evidence** for disconnects, reloads, inventories and original receipts. See [testing](TESTING.md), the [pre-release checklist](PRE_RELEASE_CHECKLIST.md), and the [isolated evidence matrix](https://github.com/JiangHanAi/EternalWorld-LeviLamina/blob/development/phase3-9-functional-20261216/docs/ISOLATED_RELEASE_EVIDENCE.md).

## Contributing and licensing

Include the branch, commit SHA, environment, and observed behavior in reports. Do not post real player information, saves, credentials, or production configuration. See [contributing](CONTRIBUTING.md) and [security reporting](SECURITY.md).

Original code is [MIT licensed](LICENSE). Upstream components keep their own licenses, listed in [third-party notices](THIRD_PARTY_NOTICES.md). This repository does not distribute BDS, LeviLamina binaries, Microsoft tooling, or vanilla game assets. EternalWorld is not affiliated with Mojang, Microsoft, or upstream LeviLamina.
