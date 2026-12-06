# Official firmware 1.1.5.19: comparison with 1.1.4.19

This report compares the two official DWARF Mini update archives and records what
that means for this add-on. **Verified** means checked against the archive bytes,
the development Mini (read-only) or decompiled code; **inferred** means a
conclusion that hardware testing has not confirmed yet.

## Archives

| | 1.1.4.19 | 1.1.5.19 |
|---|---|---|
| File | `dwarf_mini_upgrade_firmware_v1.1.4.19.zip` | `dwarf_mini_upgrade_firmware_v1.1.5.19.zip` |
| Size | 14,533,835 | 27,790,753 |
| SHA-256 | `40aed1496de64cfef08950ff769e70d1901d4b1683b51bcab1bf90184bddfb05` | `124f980ec0ce72fe2d7d6197105ea6d59c0d7add3266ac56767f56034580ddac` |
| MD5 | | `3b30833e2cc398f5b72e535ca138760b` |

The 1.1.5.19 archive pulled from the development Mini's update cache
(`/userdata/firmware/`) is byte-identical to the official download
`https://global.dwarflabapp.com/dwarf-prod/system/fireware/version/4/dwarf_mini_upgrade_firmware_v1.1.5.19.zip`
(verified). Members: 39 unchanged, 6 modified, 34 added, none removed.

## Summary

| Area | Result |
|---|---|
| Startup (`run.sh`) | Modified: exFAT USB-disk mount hardening only. The Bilbo launch line `/userdata/bin/bilbo > /dev/null 2>&1 &` is unchanged (verified). |
| Bilbo | Modified: cloud/MQTT (`photon_link`), AWS/COS uploads, motor reset and current commands, focus mechanical-limit measurement, SHO filter strings. New libraries needed. |
| Updater `bilbo_upgrade` | Byte-identical (verified). |
| HTTP upload `/uploadFirmwareDiff` | Same fields, same version gate, same ledger write-back (verified by decompilation, see below). |
| MCU motor/RGB firmware | Byte-identical `mcu/motor.bin`, `mcu/rgb.bin` (verified). |
| Camera | Sensor drivers (`imx662_12bit.ko`, `os02k10_12bit.ko`) and IQ tuning files byte-identical (verified). |
| Network | `hostapd.conf`, `udhcpd.conf`, `as_ap.sh`, `S50usbdevice`, `nginx.conf`, `vsftpd.conf` byte-identical (verified). |
| New init script | `S00emmc-clock.sh` into `/etc/init.d` (sets the eMMC clock before mounts). |
| Libraries | New Poco, AWS C/C++ SDK, COS SDK, OpenSSL 1.1, curl, s2n and zlib into `/userdata/lib`. |
| Ledger | `/userdata/config/factory/firmware_version.json` patch 4 -> 5. |

## Startup and boot order

Boot order on the Mini (verified on the device): BusyBox init runs
`/etc/init.d/S??*` in `ls` order. `S20linkmount` mounts `/userdata`;
`S21appinit` runs `/oem/usr/bin/RkLunch.sh`, which runs `/userdata/run.sh`.
1.1.5.19 adds `S00emmc-clock.sh`. The official update rewrites
`/userdata/run.sh` with the archive copy (MD5 `46b9c850e4b129e0dc4d72dd0765208d`
on the device, equal to the archive), which removes the add-on launcher. Init
hooks in `/etc/init.d` that the archive does not list are left alone: on the
development Mini `S18openmini-stop` and `S20openmini-usb-telnet` survived.

The only functional change in `run.sh` is in `mount_U_disk` (exFAT with a
timeout, eMMC clock). The add-on replaces exactly one line (the Bilbo launch),
so the existing launcher replacement applies unchanged.

## Bilbo

Size 10,184,836 -> 11,919,908. New dynamic dependencies: `libaws-cpp-sdk-*`,
`libcossdk-shared`, `libPoco*`, `libssl.so.1.1`, `libcrypto.so.1.1`. New strings
include photon_link status and MQTT messages, `firmware-upload`,
`mcu_upgrade`, `ReqFactoryResetMotor`, `MotorCurrent`,
`SetMotorResetParameters`, `ResetCalibrateFocus`, `requestFocusSoftLimit`,
`measure focus mechanical limit` and SHO filter names. `bin/photon_link` is in
the archive but not listed in `bin/update.json`, so it is not installed.

Hardware access paths used by stock and by this add-on (motor UART
`/dev/ttyS3` at 921600, `/dev/video0`, `/dev/video11`, `/dev/v4l-subdev2/5`,
`/dev/i2c-1`, GPIO 2/3/70/71) are provided by the kernel and modules, which the
update does not change. The add-on binaries need only `libc.so.0` (uClibc) and
are unaffected by the new libraries.

### Upload handler (static analysis)

Both Bilbo builds were decompiled (Ghidra); the functions are unnamed, so
addresses are given. Handler: 1.1.4.19 `0x0040feb4`, 1.1.5.19 `0x004d3624`.
Applier: `0x00527f84` and `0x006181e0`, same body.

- Stages `upload -> validation -> availability -> upgrade` are the same.
- The current version is read from `/userdata/config/factory/firmware_version.json`
  (path XOR-obfuscated in the binary).
- `newVersion` must be **strictly greater** than the ledger, in both builds.
  With `updateFileType == 1` (differential), `oldVersion` must also equal the
  ledger. This add-on sends `updateFileType=0`.
- After the checks pass, Bilbo writes `newVersion` into the ledger itself.
- The file name must equal the uploaded name and use only `[A-Za-z0-9._-]`.
- New in 1.1.5.19: resumable chunked upload (`.zip.part.`) and a photon_link
  cloud admission layer. The cloud error mapper is called from a different
  router, not from `/uploadFirmwareDiff`. A runtime gate wired elsewhere cannot
  be fully excluded by static analysis.
- Not resolved statically: where `fullFileMd5` is checked. On hardware the
  vendor deleted the previous cached ZIP after the upload; the first boot
  restores it.

**Consequence:** the transport upload `1.1.5.19 -> 1.1.5.20` uses the same
accepted path as the hardware-proven `1.1.4.19 -> 1.1.4.20`. The first boot
restores the 1.1.5.19 ledger and refuses any other value, so a later official
ledger is never reset. Confirmed on hardware (below).

## Package manifests

`bin/update.json` adds `zstd -> /userdata/bin` and `S00emmc-clock.sh -> /etc/init.d`.
`config/update.json` adds the `zlog` directory -> `/userdata` and the `debug`
directory -> `/userdata/config` (`debug_config.yaml`, all options false).
`libs/update.json` is unchanged; it installs the whole `lib` directory to
`/userdata`, which now carries the new libraries. MCU and IQ manifests are unchanged.

## What this means for the add-on

- 1.1.5.19 is registered with its own pins (Bilbo, `run.sh`, updater, ledger,
  archive) and transport version 1.1.5.20, at level **verified**.
- The camera, motor and filter code paths of the add-on talk to unchanged
  drivers, MCU firmware and tuning. The new motor reset and focus-limit
  features belong to stock Bilbo and are not used by the add-on.

## Hardware results on 1.1.5.19 (2026-12-06, development Mini)

| Check | Result |
|---|---|
| Install upload 1.1.5.19 -> 1.1.5.20 (`updateFileType=0`) | accepted (`code 0`), ledger advanced to 1.1.5.20, launcher and bundle written as built |
| Vendor update cache | the vendor stores the uploaded package as `dwarf_mini_upgrade_firmware_v1.1.5.20.zip` and deletes the 1.1.5.19 ZIP |
| First boot | ledger restored to official 1.1.5.19, official ZIP restored (MD5 `3b30833e...`) |
| Management service | `S20openmini-manager` started the page on 11112 at boot; diagnostics correct |
| Hardware owner | exactly one at every check: stock under the controller, Alpaca after handoff, stock again |
| Handoff | stock -> Alpaca about 14 s, Alpaca -> stock about 40 s, no errors |
| Camera | 1 s exposure, 1920x1080 RAW (Bayer) ImageBytes download |
| Filter wheel | Astro / Duo-Band / Dark; Dark and back to Astro in about 0.2 s each |
| Mount | MoveAxis 2 deg/s for 0.5 s each way on both axes; slewing reported and stopped |
| Focuser | absolute, max 702; 30 -> 32 -> 30 exactly |
| Stock after return | official services (80, 554, 8082, 9900) listening |

Not tested on 1.1.5.19: on-sky slews and sync, the removal package, and an
official update overwriting an installed add-on (covered by the sandbox tests).

## File hashes

### Modified

| File | 1.1.4.19 size | 1.1.5.19 size | 1.1.5.19 MD5 | 1.1.5.19 SHA-256 |
|---|---:|---:|---|---|
| `bin/bilbo` | 10184836 | 11919908 | `3f817d30d0643dd755b020b0d7bcb7ad` | `9ed7dfd6732c69b980ec9268dd47774b89238c5388ebdfde7272d52d88fec240` |
| `bin/run.sh` | 4931 | 4232 | `46b9c850e4b129e0dc4d72dd0765208d` | `25f38383cc6b0b6d43dbf8194cb4e062b51ef131343051277b4aa02c0e7f1b8a` |
| `bin/update.json` | 1828 | 2154 | `581962c835003cbd2b35e57445a0414f` | `0997a7dc41dc43ab133248b548859cdc5ad6f9faabbac669bf19b4246f8e7fc9` |
| `config/bilbo_config.json` | 173 | 173 | `9416a0aa8dbdcc40b98a164a5f1280a8` | `70a66c33d0e867e8fc2a35fea04f379a46c46106fc8781b33f423f4b89787f02` |
| `config/factory/firmware_version.json` | 88 | 88 | `81225ccad036b0652387709ef639b338` | `228b185a11cf4eb6f3ed74d69800cdd77887be3adf020c8d9f2daf5303ef9c33` |
| `config/update.json` | 1584 | 1898 | `604d10f1ac5a22e3348c2b79fc5d0c0e` | `afd1532981f4823c7b7ce88fd00730476e387427cf37ed0c69076a9e7e527053` |

### Added

| Added file | Size | MD5 | SHA-256 |
|---|---:|---|---|
| `bin/S00emmc-clock.sh` | 428 | `7515d53dce3500774bd52c2c551b053f` | `4f6be8a38819cf8d3edf30635e41c1acef64fd9c97ef036df99610830580ffe3` |
| `bin/photon_link` | 9630180 | `10ac92a6e6fda5728c9890c0e693aa1c` | `9a99a2a384eb8cbb86664457d6dd8e50eeec28c578941c4e79344b3c6c42241b` |
| `bin/zstd` | 976816 | `4e190ef42ce34378a8a98aaa97ce58a5` | `4ebc633d76e612a693f2cf80021d543073ddc8ae315a60e150cd024c07122696` |
| `config/debug/debug_config.yaml` | 1403 | `c60f6a76a8fe8489046ed7ef15cb5fb5` | `59172dbd746b690683474f9b637695ccdaf67f35d0ed1dcb09e03c0b7c32b020` |
| `config/zlog/zlog.conf` | 483 | `41ae23020c933f74406217a066d4c9f5` | `997743ac4aff897526c97fd923967f9fb355dcf4d951ec4a4fb8256a61680df6` |
| `docs/debug_config.md` | 1029 | `c09c784a3a3ae5ad9e50c440a4bce00d` | `e83eb501c613be00070d9b833655ecec19e22e6806bf0e0c3c5823f3bc1ffd0b` |
| `libs/lib/libPocoCrypto.so.101` | 337276 | `16d472df73591e2c70cc874b6ce3b81b` | `dc691245d2015cd1fbe7d29349d4dfc026e80f792226bdff9179ed0b2b47cea5` |
| `libs/lib/libPocoFoundation.so.101` | 2782468 | `3c70ce0800bf4a7dcf8bf5367b4fe8fd` | `45eb9c300c8c5e18bbd5748d4e32baa9f84262bf2034e36c653224a1a67fc5e1` |
| `libs/lib/libPocoJSON.so.101` | 432652 | `0c94286e5877d48a6d8e209fac8b694a` | `ead116243f13942e06c53205291392eefae729cbd93f9dadafc85881cf1e5e7d` |
| `libs/lib/libPocoNet.so.101` | 1636612 | `db7ede0b4921bc44b3e45b9a2b0aac4f` | `0aa10c372aba91bffbee3ed41d12e863c868d99157d091124572b394b61b5701` |
| `libs/lib/libPocoNetSSL.so.101` | 368520 | `48fd6a295935188f626e20745aeaa239` | `8b703a9d665b243c6bf2942c0c87f77aecc537f1754b37311604f29ddfaa8d21` |
| `libs/lib/libPocoUtil.so.101` | 566848 | `0d904bd0d46b9fa8e9ea6b182e4a5c03` | `ecbffc26c6359abe071f512d7e97594401b0072560bbf4fa0d2dc16cc444d3e1` |
| `libs/lib/libPocoXML.so.101` | 827672 | `818c9acbb744efe6a269b6c03dfa54b4` | `c0ce407878f39a0d78a9f063146cf3e1e0947cc6f2222a65d60c98dca99da3a1` |
| `libs/lib/libaws-c-auth.so.1.0.0` | 249720 | `518689c7ae9b34bbd47a4f908fb1f33b` | `3ab253ce1514cee02549492673dd624371f082cdc12d0e2536857a06a860f508` |
| `libs/lib/libaws-c-cal.so.1.0.0` | 74404 | `6346734730931abbdff8e7eb860dd01d` | `6a636557b1356c25d1358045055739f33203fa3d77ac5a23feb4892217dd98c8` |
| `libs/lib/libaws-c-common.so.1` | 337196 | `823b575eb751597533a83605737524cf` | `b9c0f6e8953a0acbc2fe8ca876bcfc8785160f6f94fa89bd1a04cc9484542f9a` |
| `libs/lib/libaws-c-compression.so.1.0.0` | 12544 | `f81979086b48cad7d28454875a625ae3` | `6dbb8efce132a90a8d48cab32949acdf53c6166d65b1b2e3f6b15cab4dfefca1` |
| `libs/lib/libaws-c-event-stream.so.1.0.0` | 95836 | `70596e2e1e3722f145d685953e5f6729` | `aafd2a481591df352bcc90618398a8bf5ca00787dc0ab2c9bd7f69158cbffc45` |
| `libs/lib/libaws-c-http.so.1.0.0` | 418440 | `845e7016601c9ef6fe0aaa4e192b716f` | `0703fb9c573ae5b0bd6cef7b0e50dd4387a9702e592325b2f8b62e5ae4640e19` |
| `libs/lib/libaws-c-io.so.1.0.0` | 304444 | `0e4e77bd0de672024d053f7d7f26c1d0` | `314c6fa74894be422b9c44031d7c3f7c2483e27887fb868affe6b82398a15953` |
| `libs/lib/libaws-c-mqtt.so.1.0.0` | 335380 | `e6b99d85e5d3f7909934c9d797d03d11` | `b14fb6e30028387d1d4a3fa0feef3b0c1a87ee5a7f8b49b367c4fcc7dca1737a` |
| `libs/lib/libaws-c-s3.so.0unstable` | 243980 | `fe09cfb4aa7f12ffcd2d63cc650950e3` | `fc7b504db7ed8b4726a1d81c97bdd095ee4539488377f0b6132830d43879e18d` |
| `libs/lib/libaws-c-sdkutils.so.1.0.0` | 106532 | `c001e9d89f484a01ada364c2a41ebc27` | `dcf4b6afbb64c8e13bdd1a0994b81b9a928b23a18cf32f15f75576cf13fc87d8` |
| `libs/lib/libaws-checksums.so.1.0.0` | 44468 | `2e27fba09645e24e33b2db52ceb8be5c` | `aefd5cb555b36c3e9e56fc3ea944dd7f8bb12c408ca1c0e3fe639261feb067b3` |
| `libs/lib/libaws-cpp-sdk-core.so` | 1839380 | `cf020405d060432d6ca171c1e696a0e2` | `136abece484aada7f4de8e080781f3e6f5c8cceb9310b1dd55cafcfa896ee5f7` |
| `libs/lib/libaws-cpp-sdk-s3.so` | 2474936 | `ba8fd50dfcfd1b74e99640be6499f9bf` | `624f901db799425c435af6dd3a63ce2c728f650bb1e5e2fb707bb0c3699f9196` |
| `libs/lib/libaws-cpp-sdk-transfer.so` | 268024 | `6bd1dfd2540d1bbd588f6d7aaaf10856` | `ac0c9494731b0bb8b3212c4833bda9c60485154de14a031509cf45a2a09f42f2` |
| `libs/lib/libaws-crt-cpp.so` | 815708 | `55b5172c9b6aa18e13e7231e63f7d536` | `195437f9416a41deb4a75fd4a979de5c06730c5529506960800e9401e217a0e6` |
| `libs/lib/libcossdk-shared.so` | 1666296 | `58413117dbfcdedfc9f5c89c9c6579b7` | `89b437300392c035c4d324f28bb47aeac1ab4c82c3acea9e6026a328c49cc9b3` |
| `libs/lib/libcrypto.so.1.1` | 2509180 | `ec4517af6aefc99be527ec4ba20bd6a7` | `fd4fe86fb4c71a75abeae5812fcad45c8b8067687b6ad5408b7143d088deb66f` |
| `libs/lib/libcurl.so.4` | 781964 | `a3068e9731e0b39057f8a40c616b5580` | `364f68f59ece579e47baeb2ec0b53008b9e7be3f72714064d1fe9930c2d2df64` |
| `libs/lib/libs2n.so.1` | 1378960 | `0fc70283e8f97ad96bc56dda1312cb8c` | `dc67cf3c1595fe9a5b81bf8533a1bdff8cace99a4b49967cd8d8b76b0b90a5eb` |
| `libs/lib/libssl.so.1.1` | 551492 | `6fab75ff143083021bde72030c24ec52` | `6b88732bacc2687b2d975ec86b6b3f10463c999d19064bf3ebd98a3cc3ee37e0` |
| `libs/lib/libz.so.1` | 118204 | `70b522d4f48e41909674c29cbe996580` | `a9b2bf171317e1228df59194f5b6130d11a115252b01e808533a9e778d633c09` |

### Unchanged

| Unchanged file | SHA-256 |
|---|---|
| `bin/S50usbdevice` | `43d36349d374b49954d7dd22e6a29a2f74c39bed8de26acb95daf350b76957df` |
| `bin/as_ap.sh` | `d2500d4511c37bc6310fe4e3d76bb2e101efe537bbe17c826475efb19443dc05` |
| `bin/astrometry.cfg` | `4441b4ca0d94ab6391390fc2e27d59aaec9ad9124f169c5af4ba3b75329c769f` |
| `bin/bilbo_upgrade` | `764e8fe6ceb5902f3c4ebce6c0084ca23efbb455f029b2d3a68241e192df5ec9` |
| `bin/dd` | `a81e550185e94dbde41e5c39286e7d7fac2d9a70347a4b8beca986ec7fc03ca6` |
| `bin/nginx` | `ae921888e5667aba06ab3b34a6216955599f104b0dbd439e30adeacd717033c6` |
| `bin/plot-constellations` | `c85a539f98aaca9eb3d92dfeb43b0b3d683c5ed9be5782220b729283ddb2a76a` |
| `bin/wcs-rd2xy` | `41e1703d5e62df886e74a1ff04081184191bc399d7ff7dd69dbbc03e67850df4` |
| `bin/wcs-xy2rd` | `1139b01f365258eff97cce1db2baacf0db35bb8bd274bb886ae9c62b800b38b9` |
| `config/default_params_configs.yaml` | `f44d2c66aae991871230653844145e01bc37cef373c2b7a81e4ac5cba927fe49` |
| `config/factory/fatigue_test.json` | `23c780f90a18f309586ad51337a07ae79ae15a82c71ca2048429f2d33474d3e5` |
| `config/fw_bcm43456c5_ag.bin` | `da071587fa9c4fada264e586865120e15bb788ea7fd93d695b785844f2d8c9b8` |
| `config/hostapd.conf` | `f006f87a791942a5388b51741e19cbc0dfdb87a07cff2f771f70fdf51885878b` |
| `config/nginx.conf` | `838b4f60e64c50f79c38cf1033cd779a3732bc1550938f3d723e746aaaeacde0` |
| `config/nvram_ap6256.txt` | `ec3e8a95380dce6c2d78aeb757cb1c44df5a6348d3361c2daaa837e6477dec39` |
| `config/udhcpd.conf` | `6b22710c3ea5526b6deea8269601b65b43d48a02d79b2d4f7cd085a8ba5d7874` |
| `config/vsftpd.conf` | `3527be17a4379f9f9892127006ab43909dc49c931ee9128c4c5765ecdcc1df65` |
| `iq/AF/os02k10_CMK-OT2115-PC1_30IRC-F16.json` | `a653a78b2dd915417aaf5b41b3222a238918ffa225b2cae7358229cd9676d390` |
| `iq/FF/os02k10_CMK-OT2115-PC1_30IRC-F16.json` | `d176a87234d01e2547b184f126978f28b8eb7d676794676b865d84b08363c433` |
| `iq/imx662_CMK-OT2022-PX1_IR0147-36IRC-8M-F20.json` | `90efd1ee959f757c9d80d1f457a28f3e19aa10dcecaa2adf9e0779f435e5a6e8` |
| `iq/update.json` | `9d2546591c89459802d6590d00da668a0a1645128a03643bac0874750a540575` |
| `libs/imx662_12bit.ko` | `407379bb864787d324be18022e26a553e16ab750cf4fbd467498a2f5f6b8c0e7` |
| `libs/lib/libbz2.so.1.0` | `ba1180474a5079f0bd63b7889c2212b40a6bf410c6ba679357870f4fd006768c` |
| `libs/lib/libexiv2.so.28` | `d4639e1004aef8657ddbad9721f9a3df93fb204f4a805cd5f5deb99b12c17e8f` |
| `libs/lib/libiot_hal_ble.so` | `a08ffe1814e2bf4dd9b2cf8b1e7ce6bb0cd3245f5200f165c1bfb617ba01af80` |
| `libs/lib/libprotobuf.so.3.19.6.0` | `66c0e8aa9e4fdb4941aa319fddb0a2de9c3b1a59b06e5e3fd4877061127df908` |
| `libs/lib/librtprocess.so.0` | `97eda62ee0c36b29e455e349c09d4bf3107be301e72284d5f8bed2e344ffd84a` |
| `libs/lib/libwcs.so.7` | `c049fcb599a42cb57f287aa5f146e90e3aca4e76924a95bb4f2830b25a247364` |
| `libs/os02k10_12bit.ko` | `c46b5f0bfe359b8ed3fb67edbde1bfde45e24b7b2e26e34955417fa65be65c09` |
| `libs/update.json` | `578fe87529393842f7726c4d381bd4bf15e898ff0be66a74c1af0a687d7871e7` |
| `mcu/motor.bin` | `239d2f553584a0f28e615075f873335ad3665964b794349f544ec18c3e945a2a` |
| `mcu/rgb.bin` | `ac2f997d5ba1e8325e29adb547da8ac6db6656dc7c1e2eb56e58cca4e3ab5c4a` |
| `mcu/update.json` | `7603472e10cb0fbe86552ede44e79516fa988d9d9fa04f459843528c9f11c7b9` |
| `mcu/update_rgb.json` | `181d0d29c61cb9eb4ee93f97393bc54def96c30a44eacbd65ab040dab1facef7` |
| `model/milky_seg.rknn` | `b753579b31c894641832a21f872d50686951f0a1b510c8899718b9f224b42803` |
| `model/skysegment.json` | `84ea0aea2707eac4ab23ebd735ba828f7961d3da2adc7f48beefbd7ffd3f665a` |
| `model/skysegment.rknn` | `227494f00953bfa321fe101b448a352c83930bebb4017a58d432f2c77165fb9e` |
| `model/u2netp_milky_320.json` | `fe6c6afaef7de5f8b3f47def684f97806a0d0d3ee98ec32bfa3c8a639d3ecbf5` |
| `model/update.json` | `d3500d339ff4e640fc01ba652f07adf7ff21ec0f3dc6907ce4cf93219f6ba418` |
