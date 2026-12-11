# Third-party notices

| Component | Use | Licence | Shipped in this repository |
|---|---|---|---|
| NOVA-SDK (`nova::protocol`, `nova::client` for tests) | protocol codec, crypto helpers, WebSocket framing | MIT (proposed) | no — built from a sibling checkout or fetched at configure time |
| nlohmann/json 3.11.3 | JSON (via NOVA-SDK) | MIT | no — vendored in NOVA-SDK |
| OpenOrbis PS4 Toolchain | optional PS4 build profile | GPL-3.0 | no — installed by the developer |
| ps5-payload-sdk / ps-payload-sdk | optional PS5 (and PS4) build profile | GPL-3.0-or-later | no — installed by the developer |

nexHEN (GPL-3.0-or-later) was studied for architecture only (data layout,
service ports, payload/plugin configuration). No nexHEN code is copied into
NOVA-HEN.

PlayStation, PS4 and PS5 are trademarks of Sony Interactive Entertainment. This
project is not affiliated with or endorsed by Sony.
