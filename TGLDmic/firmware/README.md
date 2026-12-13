# Firmware

| File | Content |
|---|---|
| `intel/sof-adl.ri` | Sound Open Firmware 2.2.0-57864 for Alder Lake, Intel production-signed and unmodified, from [thesofproject/sof-bin](https://github.com/thesofproject/sof-bin). SHA-256 `294e5a51b1d3fc4ceda57780927c2a2ec95bb5d23477f879a9fb648c6c01cb30` |
| `LICENCE.Intel` | The firmware license, copied from sof-bin |

`tools/gen-fw.py` embeds the image into `TGLDmic.kext` at build time. Only Intel's production-signed binaries are accepted by retail hardware.
