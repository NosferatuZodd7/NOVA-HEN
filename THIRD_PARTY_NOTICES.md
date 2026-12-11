# Third-party notices

| Component | Use | Licence | Shipped in this repository |
|---|---|---|---|
| NOVA-SDK (`nova::protocol`, `nova::client` for tests) | protocol codec, crypto helpers, WebSocket framing | MIT (proposed) | no — built from a sibling checkout or fetched at configure time |
| nlohmann/json 3.11.3 | JSON (via NOVA-SDK) | MIT | no — vendored in NOVA-SDK |
| ps4-payload-sdk, ps5-payload-sdk | PS4 / PS5 payload build profiles (`cmake/toolchains`) | GPL-3.0-or-later (SDK tools); bundled target libraries under their own licences (FreeBSD libc, LLVM libc++/libunwind: Apache-2.0 WITH LLVM-exception) | no — downloaded by the developer or CI; libc and libc++ are linked into the payload ELFs |

nexHEN (GPL-3.0-or-later) was studied for architecture only (data layout,
service ports, payload/plugin configuration). No nexHEN code is copied into
NOVA-HEN.

PlayStation, PS4 and PS5 are trademarks of Sony Interactive Entertainment. This
project is not affiliated with or endorsed by Sony.
