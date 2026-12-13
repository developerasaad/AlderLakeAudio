# Installation / instalação — Acer Aspire 5 A515-57

This release is intended for exact PCI 8086:51C8 / subsystem 1025:1616 on the validated laptop. ALC256 alone is not sufficient. Keep a working bootable EFI and backups. The HAL is ad-hoc signed and the kernel shares HDA resources. Do not unload the kext live.

1. Extract the release ZIP. In that folder, run `shasum -a 256 -c SHA256SUMS.txt`.
2. Mount the correct test EFI: `diskutil list` then `sudo diskutil mount diskXs1` (replace with the actual identifier). Back it up.
3. Copy TGLDmic.kext to EFI/OC/Kexts, replacing an older TGLDmic only. Use ProperTree OC Snapshot (not Clean Snapshot); verify Kernel > Add has Enabled=true, correct paths, after AppleALC. Retain Lilu, AppleALC, SimpleHDA and graphics config as appropriate to your working EFI.
4. Preserve existing boot-args; add `-tgldmicadlsvc`. Remove `-tgldmicadlcap`, `-tgldmicadlboot`, `-tgldmicoff` if present. Reboot from test EFI, wait at least 30 seconds.
5. Close recording apps. Run `bash install.sh` from the extracted directory. If an existing HAL is found it is moved outside HAL to the rollback folder; never run the script with untrusted files. Select Internal Microphone (TGLDmic) in Sound Input. Allow apps microphone access via normal macOS settings.
6. Optional diagnosis: `bash validate-rc3-siri.sh` writes acer-rc3-siri.txt to Desktop. No recording or speech transcript is collected.
7. Removal: close recording apps, run `bash uninstall.sh` (restores prior HAL if backed up), then reboot using original EFI or disable/remove TGLDmic and boot argument. Emergency boot flag: `-tgldmicoff`. Never live-unload the kernel driver.

Português: mantenha uma EFI de recuperação, use o snapshot normal, preserve o layout-id que funciona no seu computador. O P2 e a ativação por “E aí, Siri” não estão corrigidos; suspensão e outros modelos não foram validados. O instalador não modifica EFI, SIP, AMFI, TCC ou SMBIOS. A kext continua na versão 0.5.2, HAL 0.5.3.
