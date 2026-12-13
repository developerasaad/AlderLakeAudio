#!/bin/zsh
# Copyright (c) 2026 Asaad Khan. All rights reserved.
set -euo pipefail
root=${0:A:h:h}
version=$(<"$root/VERSION")
out="$root/release/AlderLakeAudio-$version-Sequoia-x86_64"
deps=${ALDERLAKE_AUDIO_DEPS:-$root/.dependencies}
[[ -d "$deps/Lilu/.git" && -d "$deps/MacKernelSDK/Headers" ]] || "$root/Scripts/fetch-dependencies.sh"
rm -rf "$out" "$root/release/stage" "$root/release/packages"
mkdir -p "$out/Kexts" "$root/release/stage/root/Library/Audio/Plug-Ins/HAL" "$root/release/stage/root/Library/Application Support/AlderLakeAudio" "$root/release/stage/root/Library/LaunchAgents" "$root/release/packages"
ln -sfn "$deps/MacKernelSDK" "$root/AppleALC/MacKernelSDK"
ln -sfn "$deps/MacKernelSDK" "$deps/Lilu/MacKernelSDK"
if [[ ! -f "$root/AppleALC/Lilu.kext/Contents/Resources/Headers/kern_api.hpp" ]]; then
  (cd "$deps/Lilu" && xcodebuild -configuration Debug -arch x86_64 -jobs 1)
  cp -R "$deps/Lilu/build/Debug/Lilu.kext" "$root/AppleALC/Lilu.kext"
fi
(cd "$root/AppleALC" && bash Tools/zlib_pack.command && xcodebuild -configuration Release -arch x86_64 -jobs 1)
make -C "$root/TGLDmic/kext" clean
make -C "$root/TGLDmic/kext" SDK="$deps/MacKernelSDK" FW_ADL="$root/TGLDmic/firmware/intel/sof-adl.ri"
make -C "$root/TGLDmic/hal" clean
make -C "$root/TGLDmic/hal"
swift test --package-path "$root/AudioService"
swift build -c release --arch x86_64 --package-path "$root/AudioService"
cp -R "$root/AppleALC/build/Release/AppleALC.kext" "$out/Kexts/AppleALC.kext"
cp -R "$root/TGLDmic/kext/build/TGLDmic.kext" "$out/Kexts/TGLDmic.kext"
cp -R "$root/TGLDmic/hal/build/TGLDmic.driver" "$root/release/stage/root/Library/Audio/Plug-Ins/HAL/TGLDmic.driver"
cp "$root/AudioService/.build/x86_64-apple-macosx/release/audioservice" "$root/release/stage/root/Library/Application Support/AlderLakeAudio/audioservice"
cp "$root/AudioService/com.asaadkhan.alderlakeaudio.service.plist" "$root/release/stage/root/Library/LaunchAgents/"
chmod 755 "$root/release/stage/root/Library/Application Support/AlderLakeAudio/audioservice"
cp -R "$root/LICENSES" "$root/release/stage/root/Library/Application Support/AlderLakeAudio/LICENSES"
cp "$root/NOTICE" "$root/release/stage/root/Library/Application Support/AlderLakeAudio/NOTICE"
cp "$root/LICENSE" "$root/release/stage/root/Library/Application Support/AlderLakeAudio/LICENSE"
pkgbuild --root "$root/release/stage/root" --scripts "$root/Packaging/scripts/install" --identifier com.asaadkhan.alderlakeaudio --version "$version" --install-location / --ownership recommended "$root/release/packages/AlderLakeAudio-component.pkg"
productbuild --package "$root/release/packages/AlderLakeAudio-component.pkg" "$out/AlderLakeAudio.pkg"
pkgbuild --nopayload --scripts "$root/Packaging/scripts/uninstall" --identifier com.asaadkhan.alderlakeaudio.uninstall --version "$version" "$root/release/packages/Uninstall-AlderLakeAudio-component.pkg"
productbuild --package "$root/release/packages/Uninstall-AlderLakeAudio-component.pkg" "$out/Uninstall-AlderLakeAudio.pkg"
cp "$root/Docs/Installation.md" "$out/Installation.md"
cp "$root/NOTICE" "$out/NOTICE"
cp "$root/LICENSE" "$out/LICENSE"
cp -R "$root/LICENSES" "$out/LICENSES"
(cd "$root/release" && ditto -c -k --keepParent "AlderLakeAudio-$version-Sequoia-x86_64" "AlderLakeAudio-$version-Sequoia-x86_64.zip")
(cd "$root/release" && shasum -a 256 "AlderLakeAudio-$version-Sequoia-x86_64.zip" > "AlderLakeAudio-$version-Sequoia-x86_64.zip.sha256")
echo "$out"
