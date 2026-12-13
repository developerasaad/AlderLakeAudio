# Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
# TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
# Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
# See LICENSE and NOTICE at the repository root.
"""Source contract checks; not a substitute for compiled or hardware tests."""
import pathlib
import plistlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
KEXT = ROOT / "kext" / "TGLDmic"


class ObserverContract(unittest.TestCase):
    def test_pci_matching_is_the_supported_controller_only(self):
        with (KEXT / "Info.plist").open("rb") as handle:
            plist = plistlib.load(handle)
        matches = plist["IOKitPersonalities"]["TGLDmic"]["IOPCIPrimaryMatch"].split()
        self.assertEqual(matches, ["0x51c88086"])
    def test_probe_accepts_only_the_supported_controller(self):
        src = (KEXT / "TGLDmic.cpp").read_text()
        probe = src.split("IOService *TGLDmic::probe(IOService *provider, SInt32 *score) {", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (pciId != 0x51c88086u) {", probe)
        self.assertLess(probe.index("if (pciId != 0x51c88086u) {"), probe.index("return super::probe(provider, score);"))
        self.assertEqual(probe.count("super::probe("), 1)
        for removed in ("-tgldmiccml", "-tgldmictgl", "-tgldmicforce", "kPlatformTigerLake", "kPlatformCometLake"):
            self.assertNotIn(removed, probe)
    def test_observer_returns_before_bar_mapping(self):
        src = (KEXT / "TGLDmic.cpp").read_text()
        start = src.split("bool TGLDmic::start(IOService *provider) {", 1)[1]
        observer = start.split("    bar0 = pci->mapDeviceMemoryWithRegister", 1)[0]
        # Only the opted-in capture service and the read-only observer, both of
        # which require a matched board, get past this point.
        self.assertIn("if (!captureServiceEnabled && !observerMode) {", observer)
        self.assertIn('captureServiceEnabled = hardwareMatched && captureServiceRequested() && !bootArg("-tgldmicmsicap");', observer)
        self.assertIn("observerMode = hardwareMatched && !captureServiceEnabled;", observer)
        self.assertIn("return true;", observer)
        for forbidden in ("mapDeviceMemory", "configWrite", "bootDsp(", "joinPowerParent(", "registerService("):
            self.assertNotIn(forbidden, observer)
    def test_boot_rejects_unmatched_board_before_hardware(self):
        src = (KEXT / "DspBoot.cpp").read_text()
        boot = src.split("bool TGLDmic::bootDsp() {", 1)[1]
        guard = boot.split("bootState = 0;", 1)[0]
        self.assertIn("if (!captureServiceEnabled || !hardwareMatched) {", guard)
        self.assertIn("captureServiceEnabled && !Lifecycle::captureStartAllowed(DmicHardware::ipc3ScriptAvailable)", guard)
        self.assertIn("return false;", guard)
        for forbidden in ("w32(", "dw32(", "cfgWrite", "mapDeviceMemory"):
            self.assertNotIn(forbidden, guard)
        profile = (KEXT / "DmicHardwareProfile.hpp").read_text()
        self.assertIn("constexpr bool ipc3ScriptAvailable = true;", profile)
        self.assertNotIn("constexpr bool ipc3ScriptAvailable = false;", profile)
    def test_capture_service_uses_profile_values(self):
        # The service replays the DmicHardware arrays, programs the capture SD_FMT,
        # patches PCM_PARAMS from the capture geometry and checks FW_READY against
        # the profile ABI.
        prof = (KEXT / "CaptureProfile.hpp").read_text()
        script_block = prof.split("constexpr DmicServiceScript kCaptureScript = {", 1)[1].split("};", 1)[0]
        for name in ("DmicHardware::setup", "DmicHardware::start", "DmicHardware::stop", "DmicHardware::teardown"):
            self.assertIn(name, script_block)
        self.assertNotIn("nullptr", script_block)
        self.assertIn("constexpr Geometry kCaptureGeometry {DmicHardware::channels, DmicHardware::frameBytes, DmicHardware::ringBytes,", prof)
        cap = (KEXT / "Capture.cpp").read_text()
        self.assertIn("CaptureProfile::patchPcmParams(buf, m.words, CaptureProfile::kCaptureGeometry, (uint32_t)ptBuf.iova, capStreamTag)", cap)
        prepare = cap.split("bool TGLDmic::prepareCaptureStream(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("const uint16_t fmt = CaptureProfile::kCaptureGeometry.hdaFormat;", prepare)
        self.assertIn("static_assert(SleepWake::quiesceFitsBudget(COUNT(DmicHardware::stop), COUNT(DmicHardware::teardown))", cap)
        boot = (KEXT / "DspBoot.cpp").read_text()
        self.assertIn("if (abi != DmicHardware::firmwareAbi) { fail(\"FW_READY ABI mismatch\", abi); break; }", boot)
        self.assertIn("const unsigned char *fwData = kSofAdlRi;", boot)
        # The firmware SHA-256 is checked before the service registers, so
        # getInfo reports CaptureReady only after a match.
        start = (KEXT / "TGLDmic.cpp").read_text().split("bool TGLDmic::start(IOService *provider) {", 1)[1]
        self.assertLess(start.index("verifyFirmwareIntegrity(kSofAdlRi, kSofAdlRiSize, DmicHardware::firmwareBytes"),
                        start.index("registerService();"))
    def test_removed_profiles_and_boot_arguments_are_gone(self):
        self.assertFalse((KEXT / "AcerDmicProfile.hpp").exists())
        sources = "\n".join(p.read_text() for p in list(KEXT.glob("*.cpp")) + list(KEXT.glob("*.hpp")))
        for removed in ("AcerDmic::", '#include "AcerDmicProfile.hpp"', "adlBootOnly", "adlService", "adlCapture", "kSofTglRi", "kSofCmlRi",
                        "kIpc_setup", "kPlatformTigerLake", "kPlatformCometLake", "captureTest", "captureAcer",
                        "Policy::Shared", "setBusMasterEnable"):
            self.assertNotIn(removed, sources)
        for arg in ('"-tgldmicadlboot"', '"-tgldmicadlcap"', '"-tgldmicadlsvc"', '"-tgldmiccml"', '"-tgldmictgl"',
                    '"-tgldmicforce"', '"-tgldmicboot"', '"-tgldmiccap"', '"-tgldmic"', '"-tgldmickeep"',
                    '"-tgldmicdsp"', '"tgldmicdelay"', '"tgldmicfw"', '"tgldmiccoremask"', '"tgldmicsnoop"',
                    '"tgldmicin"'):
            self.assertNotIn(arg, sources)
        self.assertIn('bootArg("-tgldmicservice")', sources)
        self.assertIn('bootArg("-tgldmicmsisvc")', sources)
        firmware = (ROOT / "tools" / "gen-fw.py").read_text()
        self.assertNotIn("kSofTglRi", firmware)
        self.assertNotIn("kSofCmlRi", firmware)
    def test_controller_writes_go_through_guard(self):
        # Every BAR0, BAR4 and PCI config write goes through the HdaAccess guard
        # (host-tested in tests/host_hda_access.cpp).
        hpp = (KEXT / "TGLDmic.hpp").read_text()
        stores = [l for l in hpp.splitlines() if re_store(l)]
        self.assertEqual(len(stores), 4, stores)
        for line in stores:
            self.assertTrue("bar0WriteOk(" in line or "bar4WriteAllowed(" in line, line)
        sources = {p.name: p.read_text() for p in KEXT.glob("*.cpp")}
        for name, src in sources.items():
            self.assertNotRegex(src, r"\bhda\s*(\[|\+)", name)
            self.assertNotRegex(src, r"\bdsp\s*(\[|\+)", name)
            if name != "TGLDmic.cpp":
                self.assertNotIn("configWrite", src, name)
            # PCI Command (bus mastering) belongs to IOPCIFamily/AppleHDA (K13).
            self.assertNotIn("setBusMasterEnable", src, name)
        self.assertEqual(sources["TGLDmic.cpp"].count("configWrite"), 2)
        guard = sources["TGLDmic.cpp"].split("bool TGLDmic::cfgWrite32(", 1)[1].split("// Fixed descriptor check", 1)[0]
        self.assertEqual(guard.count("configWrite"), 2)
        self.assertEqual(guard.count("pciWriteAllowed("), 2)
    def test_restricted_policy_and_fixed_descriptors(self):
        src = (KEXT / "TGLDmic.cpp").read_text()
        self.assertIn("return hardwareMatched && captureServiceEnabled ? HdaAccess::Policy::Strict : HdaAccess::Policy::ReadOnly;", src)
        self.assertIn("if (captureServiceEnabled && gate && timer) registerService();", src)
        cap = (KEXT / "Capture.cpp").read_text().split("bool TGLDmic::startService(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("selectFixedDescriptor(false)", cap)
        self.assertNotIn("for (", cap.split("if (idx==UINT32_MAX)", 1)[0])
        boot = (KEXT / "DspBoot.cpp").read_text()
        self.assertIn("w32(sd, r32(sd) | HDA::SD_CTL_RUN);", boot)
        self.assertNotIn("| HDA::SD_CTL_RUN | SD_CTL_INT_MASK", boot)
        self.assertNotIn("HDA::SD_CTL_RUN | (captureServiceEnabled ? 0u : SD_CTL_INT_MASK)", boot)
        self.assertIn("PCI_DEVC_NSNPEN)) {\n            fail(\"DEVC no-snoop (NSNPEN) clear; DEVC not written\"", boot)
        loader = boot.split("bool TGLDmic::bootDsp() {", 1)[1]
        self.assertIn("const HdaAccess::Selection sel = selectFixedDescriptor(true);", loader)
        # The gating sequence is the pure FailureIsolation code
        # (host-tested in tests/host_failure_isolation.cpp); gating() calls it.
        gating = boot.split("void TGLDmic::gating(bool enable) {", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("FailureIsolation::gatingOff(r, gatingState)", gating)
        self.assertIn("FailureIsolation::gatingRestore(r, gatingState)", gating)
        fi = (KEXT / "FailureIsolation.hpp").read_text()
        restore = fi.split("template <class R> bool gatingRestore(R &r, Gating &g) {", 1)[1].split("\n}\n", 1)[0]
        self.assertEqual(restore.count("HdaAccess::restoreBits("), 3)
        self.assertNotIn("savedPgctl);", restore)
    def test_user_client_requires_the_capture_service(self):
        uc = (KEXT / "TGLDmicUserClient.cpp").read_text()
        start = uc.split("bool TGLDmicUserClient::start(IOService *provider) {", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (!owner || !owner->captureServiceEnabled || !trustedAudioClient || !super::start(provider))", start)
    def test_service_boot_arguments_are_one_request(self):
        # -tgldmicservice and its earlier name -tgldmicmsisvc are read in exactly
        # one place and combined into one request. The service flag and the
        # identity opt-in both use that request, so either argument, or both,
        # enables the same hardware-gated service once.
        src = (KEXT / "TGLDmic.cpp").read_text()
        helper = src.split("static bool captureServiceRequested() {", 1)[1].split("\n}\n", 1)[0]
        self.assertEqual(helper.strip(), 'return bootArg("-tgldmicservice") || bootArg("-tgldmicmsisvc");')
        sources = "\n".join(p.read_text() for p in list(KEXT.glob("*.cpp")) + list(KEXT.glob("*.hpp")))
        self.assertEqual(sources.count('bootArg("-tgldmicservice")'), 1)
        self.assertEqual(sources.count('bootArg("-tgldmicmsisvc")'), 1)
        self.assertEqual(src.count("captureServiceRequested()"), 3)
        self.assertIn('bool optedIn = captureServiceRequested() || bootArg("-tgldmicmsiboot") || bootArg("-tgldmicmsicap");', src)
        self.assertIn("bool pciMatched = Enhanced::matchesControllerIdentity(hwVendorDevice, hwSubsystem, kSofAdlRiSize, optedIn);", src)
        start = src.split("bool TGLDmic::start(IOService *provider) {", 1)[1]
        self.assertEqual(start.count("captureServiceEnabled = "), 1)
        self.assertEqual(start.count("matchHardwareProfile();"), 1)
        # Docs name the canonical argument and keep the earlier one working.
        install = (ROOT.parent / "Docs" / "Installation.md").read_text()
        self.assertIn("-tgldmicservice", install)
        self.assertIn("-tgldmicmsisvc", install)
def re_store(line):
    """A raw volatile MMIO store in a TGLDmic.hpp helper."""
    return ("= v;" in line) and ("hda" in line or "dsp" in line)
if __name__ == "__main__":
    unittest.main()
