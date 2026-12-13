# Makefile — MSIRoutingCoordinator (MSI Modern 14 C12MO Routing_Coordinator, task 11.7)
#
# SwiftPM build; only public macOS SDK frameworks (CoreAudio, IOKit,
# CoreFoundation, Foundation), so the Command Line Tools are enough.
#
# Targets:
#   make                 release build (x86_64)
#   make debug           debug build
#   make test            unit tests + Python-reducer equivalence vectors
#   make check-vectors   fail if the vectors no longer match tools/routing.py
#   make check-nostream  fail if the sources use any audio-I/O API (Req 10.13)
#   make check-nowrite   fail if the sources write anything but the default input, or touch the
#                        default output / system output (Req 12.6, task 11.7 input-only)
#   make lint-plist      plutil -lint the LaunchAgent plist
#   make clean
SHELL := /bin/sh
BINNAME := MSIRoutingCoordinator
WS := $(abspath ../..)
PYTHON ?= $(shell [ -x $(WS)/tools/.venv/bin/python ] && echo $(WS)/tools/.venv/bin/python || echo python3)

.PHONY: all release debug test check-vectors check-nostream check-nowrite lint-plist clean
all: release

release: check-nostream check-nowrite
	swift build -c release --arch x86_64
	@echo "binary: $$(swift build -c release --arch x86_64 --show-bin-path)/$(BINNAME)"

debug:
	swift build

test: check-vectors check-nostream check-nowrite lint-plist
	swift test

check-vectors:
	$(PYTHON) $(WS)/tools/gen_routing_vectors.py --check

# Req 10.13: the coordinator opens no audio stream. Only AudioObject property
# calls are allowed; any IOProc / AudioUnit / AudioQueue / AVAudio use fails.
check-nostream:
	@hits=$$(grep -nE 'AudioDeviceCreateIOProcID|AudioDeviceAddIOProc|AudioDeviceStart|AudioOutputUnit|AudioUnit|AudioComponent|AudioQueue|AVAudio|AVCapture|import AVFoundation|import AudioToolbox' \
	    Sources/*/*.swift | grep -vE '^[^:]+:[0-9]+:[[:space:]]*//'); \
	 if [ -n "$$hits" ]; then echo "$$hits"; echo "FAIL: audio I/O API used (Req 10.13)"; exit 1; \
	 else echo "OK: no audio stream API in Sources (Req 10.13)"; fi

# Req 12.6 / Option A (task 13.2) and the input-only rework (task 11.7, owner
# direction: output is native AppleHDA/macOS). The coordinator writes the
# default INPUT and nothing else:
#   * exactly one AudioObjectSetPropertyData call (CoreAudioSystem.setDefaultInput),
#     and its address is kAudioHardwarePropertyDefaultInputDevice;
#   * neither output-default selector (DefaultOutputDevice,
#     DefaultSystemOutputDevice) nor their four-character codes ('dOut', 'sOut',
#     as text, hex or decimal) appears anywhere in Sources: no read, write or
#     listener on the default output or system output;
#   * no mute, volume, data-source or level/boolean control property: the
#     speaker is muted only by AppleHDA on 0x21 presence.
check-nowrite:
	@src=$$(grep -nE . Sources/*/*.swift | grep -vE '^[^:]+:[0-9]+:[[:space:]]*//'); \
	 sets=$$(printf '%s\n' "$$src" | grep -c 'AudioObjectSetPropertyData'); \
	 setaddr=$$(grep -h -B3 'AudioObjectSetPropertyData' Sources/*/*.swift | grep -c 'address(kAudioHardwarePropertyDefaultInputDevice)'); \
	 bad=$$(printf '%s\n' "$$src" | grep -E 'kAudioDevicePropertyMute|kAudioDevicePropertyVolume|kAudioDevicePropertyDataSource([^s]|$$)|VirtualMainVolume|VirtualMasterVolume|kAudioLevelControl|kAudioBooleanControl|AudioHardwareServiceSetPropertyData|AudioDeviceSetProperty'); \
	 out=$$(printf '%s\n' "$$src" | grep -E "Default(System)?OutputDevice|[\"']dOut[\"']|[\"']sOut[\"']|0x644[fF]7574|0x734[fF]7574|1682929012|1934587252"); \
	 if [ "$$sets" -ne 1 ] || [ "$$setaddr" -ne 1 ] || [ -n "$$bad" ] || [ -n "$$out" ]; then \
	   echo "AudioObjectSetPropertyData call sites: $$sets (want 1); with the default-input address: $$setaddr (want 1)"; \
	   printf '%s\n' "$$bad" "$$out" | grep . ; \
	   echo "FAIL: the coordinator may write only the default input; output is native AppleHDA/macOS (Req 12.6, task 11.7)"; exit 1; \
	 else echo "OK: only the default input is written; no DefaultOutput/SystemOutput read, write or listener; no speaker, mute, volume or data-source write"; fi
# plutil accepts "--" inside an XML comment; expat (plistlib, used by
# scripts/build-all.sh) does not, so both parsers must accept the file.
lint-plist:
	plutil -lint com.msi.routingcoordinator.plist
	@$(PYTHON) -c 'import plistlib, sys; [print(p + ": plistlib OK") for p in sys.argv[1:] if plistlib.load(open(p, "rb")) is not None]' \
	    com.msi.routingcoordinator.plist ../jack-agent/com.msi.jackagent.plist

clean:
	swift package clean 2>/dev/null || true
	rm -rf .build build
