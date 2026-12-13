# Makefile — MSIJackAgent (MSI Modern 14 C12MO Jack_Event_Path agent, task 6.6,
# observational: GET verbs only)
#
# Primary build is SwiftPM (`swift build`). A raw `swiftc` fallback target is
# provided for environments that prefer a direct compile. Both use only public
# macOS SDK frameworks (CoreAudio, IOKit, CoreFoundation, Foundation) that ship
# with the Command Line Tools, so full Xcode is NOT required for this agent.
#
# Targets:
#   make               -> check-nowrite, then release build via SwiftPM (default)
#   make debug         -> debug build via SwiftPM
#   make test          -> check-nowrite, then the unit tests (no hardware needed)
#   make check-nowrite -> fail if Sources/ can express a codec write (see below)
#   make swiftc        -> direct swiftc compile of the executable (fallback)
#   make clean         -> remove build products
SHELL := /bin/sh
BINNAME := MSIJackAgent
BUILDDIR := build
SDK := $(shell xcrun --show-sdk-path 2>/dev/null)

.PHONY: all release debug test check-nowrite swiftc clean

all: release

release: check-nowrite
	swift build -c release
	@echo "binary: $$(swift build -c release --show-bin-path)/$(BINNAME)"

debug:
	swift build

test: check-nowrite
	swift test

# Observational agent (owner direction, task 6.6): the sources must not be able
# to write codec state. With // comments removed, Sources/*/*.swift must contain
#   * no 12-bit SET verb opcode literal 0x7xx (SET_PIN_WIDGET_CONTROL 0x707,
#     SET_UNSOLICITED_ENABLE 0x708, SET_EAPD 0x70C, ...), 0x3xx (SET_AMP_GAIN_MUTE),
#     0x5xx (SET_COEF_INDEX) or 0x4xx (SET_PROC_COEF);
#   * no SET_* identifier, setPinCtl, setEAPD, and no COEF helper (coef/Coef/COEF);
#   * exactly one IOConnectCallScalarMethod call, in VerbClient.swift (the
#     transport of ReadOnlyVerbConduit), and no other IOConnectCall* variant;
#   * exactly one ReadOnlyVerbConduit construction, in VerbClient.swift.
# The same rules run in swift test (Tests/JackAgentCoreTests/SourceNoWriteTests.swift).
check-nowrite:
	@src=$$(for f in Sources/*/*.swift; do sed -E 's://.*$$::' "$$f" | grep -nE . | sed "s|^|$$f:|"; done); \
	 ops=$$(printf '%s\n' "$$src" | grep -E '0[xX]0*[3457][0-9A-Fa-f]{2}([^0-9A-Fa-f_]|$$)'); \
	 ids=$$(printf '%s\n' "$$src" | grep -E '\bSET_[A-Z_]+|setPinCtl|setEAPD|[Cc][Oo][Ee][Ff]'); \
	 calls=$$(printf '%s\n' "$$src" | grep -c 'IOConnectCallScalarMethod('); \
	 callsvc=$$(printf '%s\n' "$$src" | grep 'IOConnectCallScalarMethod(' | grep -c '^Sources/MSIJackAgent/VerbClient.swift:'); \
	 other=$$(printf '%s\n' "$$src" | grep -E 'IOConnectCall(Method|StructMethod|AsyncMethod|AsyncScalarMethod|AsyncStructMethod)'); \
	 conduits=$$(printf '%s\n' "$$src" | grep 'ReadOnlyVerbConduit *[({]' | grep -v 'class ReadOnlyVerbConduit' | grep -c '^Sources/MSIJackAgent/VerbClient.swift:'); \
	 conduitsall=$$(printf '%s\n' "$$src" | grep 'ReadOnlyVerbConduit *[({]' | grep -vc 'class ReadOnlyVerbConduit'); \
	 if [ -n "$$ops$$ids$$other" ] || [ "$$calls" -ne 1 ] || [ "$$callsvc" -ne 1 ] \
	    || [ "$$conduits" -ne 1 ] || [ "$$conduitsall" -ne 1 ]; then \
	   printf '%s\n' "$$ops" "$$ids" "$$other" | grep . ; \
	   echo "IOConnectCallScalarMethod calls: $$calls (want 1, in VerbClient.swift: $$callsvc); ReadOnlyVerbConduit constructions: $$conduitsall (want 1, in VerbClient.swift: $$conduits)"; \
	   echo "FAIL: the jack agent must send GET verbs only (no SET verb, COEF, pin-control or EAPD write)"; exit 1; \
	 else echo "OK: no SET verb opcode, setPinCtl/setEAPD or COEF helper in Sources; one GET-only conduit"; fi

# Direct swiftc fallback: build the core as a module/static lib, then link the
# executable against it. Output: $(BUILDDIR)/$(BINNAME).
swiftc: check-nowrite
	mkdir -p $(BUILDDIR)
	xcrun swiftc -O -sdk "$(SDK)" -parse-as-library \
	  -module-name JackAgentCore \
	  -emit-module -emit-module-path $(BUILDDIR)/JackAgentCore.swiftmodule \
	  -emit-library -static -o $(BUILDDIR)/libJackAgentCore.a \
	  Sources/JackAgentCore/*.swift
	xcrun swiftc -O -sdk "$(SDK)" \
	  -I $(BUILDDIR) -L $(BUILDDIR) -lJackAgentCore \
	  -o $(BUILDDIR)/$(BINNAME) \
	  Sources/MSIJackAgent/*.swift \
	  -framework CoreAudio -framework IOKit -framework CoreFoundation -framework Foundation
	@echo "binary: $(BUILDDIR)/$(BINNAME)"

clean:
	swift package clean 2>/dev/null || true
	rm -rf .build $(BUILDDIR)
