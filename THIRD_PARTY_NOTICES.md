# Third-party notices

| Component | Use | Licence | Shipped in this repository |
|---|---|---|---|
| NOVA-SDK (`nova::protocol`, `nova::client` for tests), pinned commit `09879c2` | protocol codec, crypto helpers, WebSocket framing | Apache-2.0, see below | no — built from a sibling checkout or fetched at configure time |
| nlohmann/json 3.11.3 | JSON (via NOVA-SDK) | MIT | no — vendored in NOVA-SDK |
| ps4-payload-sdk v0.9 | PS4 payload build profile (`cmake/toolchains/ps4.cmake`) | GPL-3.0-or-later, see below | no — downloaded by the developer or CI |
| ps5-payload-sdk v0.50 | PS5 payload build profile (`cmake/toolchains/ps5.cmake`) | GPL-3.0-or-later, see below | no — downloaded by the developer or CI |

## NOVA-SDK

NOVA-SDK is licensed under the Apache License, Version 2.0 (its `LICENSE`).
The payload ELFs link `nova::protocol` statically, so a distributed ELF must
carry the SDK's `NOTICE` text, reproduced here as of the pinned commit:

```text
NOVA-SDK
Copyright 2026 NosferatuZodd7 and NOVA-SDK contributors

Licensed under the Apache License, Version 2.0 (see LICENSE).

This product bundles nlohmann/json 3.11.3 (third_party/nlohmann/json.hpp),
Copyright (c) 2013-2023 Niels Lohmann, licensed under the MIT License
(third_party/nlohmann/LICENSE.MIT). See THIRD_PARTY_NOTICES.md.
```

Apache-2.0 code may be combined into a GPL-3.0 work, so it fits the payload
ELFs described below.

## Payload SDKs

Checked on 2026-12-11 against the tagged sources:

| SDK | Release asset, sha256 | Tag commit | What the repository says |
|---|---|---|---|
| [ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk) v0.9 | `ps4-payload-sdk.zip`, `3190e88255a72161e5ce2f22a8ae8f638a2c5a9d1ff1e0209ed692d36b4d9ec5` | `1a85cb5a8ea12dc2dcfbcc878700d0d097245de7` | No LICENSE file. README, section "License": files in `include/freebsd-9.0` are under BSD licences; unless a file says otherwise, the rest is GPLv3+. Source headers: "version 3 of the License, or (at your option) any later version". |
| [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) v0.50 | `ps5-payload-sdk.zip`, `2993a69e52fea04a32bf1753318fc60b3f918ab635bdf946870e7d1849557bb2` | `4122b714c7e7a9449d403812b9d640bf7a55af3f` | LICENSE file: GNU GPL version 3 text. README, section "License": files in `include/freebsd` are under BSD licences; unless a file says otherwise, the rest is GPLv3+. Source headers as for PS4. |

The PS5 build takes the start-up code (`crt/`) from a later commit of the same repository,
`dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0`, which also knows firmware 14.23, 14.40 and 14.42; the rest is the v0.50 release.

So both are GPL-3.0-or-later, with BSD-licensed FreeBSD headers. Their C++
runtimes (libc++, libc++abi, libunwind) are built from LLVM 15.0.7 (PS4) and
LLVM 18.1.8 (PS5) and are Apache-2.0 WITH LLVM-exception.

The payload ELFs (`nova-hen-ps4.elf`, `nova-hen-ps5.elf`) statically link the
SDK's libc and C++ runtimes, so a distributed ELF is a combined work under
GPL-3.0 terms. The NOVA Runtime is GPL-3.0-or-later, which fits. Whoever distributes an
ELF must also offer the corresponding source: this repository at that commit, the
NOVA-SDK commit above, and the SDK tag above.

## Studied, not used

nexHEN (GPL-3.0-or-later) was studied for architecture only (data layout,
service ports, payload/plugin configuration), as one example of an activator.
The NOVA Runtime does not depend on it or on any other activator, and no nexHEN
code is copied into it.

PlayStation, PS4 and PS5 are trademarks of Sony Interactive Entertainment. This
project is not affiliated with or endorsed by Sony.
