# Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
# TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
# Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
# See LICENSE and NOTICE at the repository root.
# TGLDmic.driver (Core Audio HAL plug-in). Build on macOS.
OUT    = build/TGLDmic.driver
ARCH   = -arch x86_64 -mmacosx-version-min=10.15
CXXFLAGS = $(ARCH) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter
FRAMEWORKS = -framework CoreAudio -framework CoreFoundation -framework IOKit

all: $(OUT)

$(OUT): TGLDmicDriver.cpp EnhancedAudio.hpp DmaClock.hpp VersionGuard.hpp Info.plist ../kext/TGLDmic/TGLDmicShared.h ../kext/TGLDmic/LogLimit.hpp
	rm -rf $(OUT) && mkdir -p $(OUT)/Contents/MacOS
	clang++ $(CXXFLAGS) -bundle -o $(OUT)/Contents/MacOS/TGLDmic TGLDmicDriver.cpp $(FRAMEWORKS)
	cp Info.plist $(OUT)/Contents/Info.plist
	codesign -f -s - $(OUT) || true
	@echo "built $(OUT)"; nm -gU $(OUT)/Contents/MacOS/TGLDmic | grep TGLDmic_Create


clean:
	rm -rf build
