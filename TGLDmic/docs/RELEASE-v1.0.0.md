# TGLDmic-Enhanced v1.0.0 — Acer Aspire 5 A515-57 | Intel SST DMIC | ALC256 | macOS Tahoe

Final distribution of the working Acer Alder Lake microphone driver: **kernel 0.5.2 + HAL 0.5.3**. No changes to validated capture code.

**Validated hardware:** Acer Aspire 5 A515-57, Intel Core i5-12450H, Intel SST 8086:51C8 / 1025:1616, Realtek ALC256, AppleALC layout-id 56, SimpleHDA, OpenCore, macOS Tahoe 26.7.3.

**Confirmed:** native 48 kHz stereo microphone, clean voice recordings, volume/mute, built-in input classification, manual Siri, Dictation, speakers, repeated capture sessions.

**Not fixed / not validated:** P2 crackling, hands-free Hey Siri (option absent), sleep/wake, long recordings and other models/macOS versions. This is the final project release for the tested configuration, not a universal or safety-certified driver. Use a backup EFI.

Download the ZIP, verify its SHA256, install the kext in a test EFI and add `-tgldmicadlsvc`. Reboot, then run `bash install.sh` from the extracted directory. See the included installation guide.

Português: correção do microfone interno digital Intel SST do Acer Aspire 5 A515-57 com ALC256 no Hackintosh Tahoe; Siri manual, Ditado e gravações funcionando. P2 e ativação por voz não corrigidos. Use EFI de teste.

Credits: original labrouss/TGLDmic, SOF/Intel/Linux, Acidanthera, LatSOFAudio and acp6x-pdm-macos. BSD-3-Clause; separate Intel firmware licensing.
