"""Source contract checks; not a substitute for compiled or hardware tests."""
import pathlib
import plistlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
KEXT = ROOT / "kext" / "TGLDmic"


class ObserverContract(unittest.TestCase):
    def test_pci_matching_preserves_upstream(self):
        with (KEXT / "Info.plist").open("rb") as handle:
            plist = plistlib.load(handle)
        matches = plist["IOKitPersonalities"]["TGLDmic"]["IOPCIPrimaryMatch"].split()
        self.assertEqual(set(matches), {
            "0x02c88086", "0x9dc88086", "0xa3488086", "0x06c88086",
            "0xa0c88086", "0x43c88086", "0x34c88086", "0x51c88086",
        })

    def test_candidate_precedes_legacy_overrides(self):
        src = (KEXT / "TGLDmic.cpp").read_text()
        self.assertLess(src.index("if (device == 0x51C8)"),
                        src.index('if (bootArg("-tgldmiccml"))'))
        self.assertIn("kPlatformAlderLake", (KEXT / "TGLDmic.hpp").read_text())

    def test_observer_returns_before_bar_mapping(self):
        src = (KEXT / "TGLDmic.cpp").read_text()
        start = src.split("bool TGLDmic::start(IOService *provider) {", 1)[1]
        observer = start.split("    readDsp = ", 1)[0]
        self.assertIn("if (platformFamily == kPlatformAlderLake)", observer)
        self.assertIn('setProperty("EnhancedObserverOnly", !adlBootOnly)', observer)
        self.assertIn('setProperty("FirmwareBootAllowed", adlBootOnly)', observer)
        # Task 8.6/10.2: the only non-Acer ways past the observer return are the
        # opted-in MSI service and the MSI read-only observer, both of which
        # require a matched MSI board.
        self.assertIn("if (!adlBootOnly && !msiService && !msiObserver)", observer)
        self.assertIn('msiService = msiCandidate && bootArg("-tgldmicmsisvc")', observer)
        self.assertIn("msiObserver = msiCandidate && !msiService;", observer)
        self.assertIn("return true;", observer)
        self.assertIn('setProperty("ADLCaptureAllowed", adlCapture)', observer)
        for forbidden in ("mapDeviceMemory", "configWrite", "bootDsp(", "joinPowerParent(", "registerService("):
            self.assertNotIn(forbidden, observer)

    def test_boot_rejects_candidate_before_hardware(self):
        src = (KEXT / "DspBoot.cpp").read_text()
        boot = src.split("bool TGLDmic::bootDsp() {", 1)[1]
        guard = boot.split("bootState = 0;", 1)[0]
        self.assertIn("platformFamily == kPlatformAlderLake", guard)
        self.assertIn("(adl && !adlBootOnly && !msiService)", guard)
        self.assertIn("platformFamily == kPlatformUnknown", guard)
        # Task 8.6: an MSI service never boots while its IPC3 script is pending.
        self.assertIn("msiService && !Lifecycle::msiStartAllowed(MsiDmic::ipc3ScriptAvailable)", guard)
        self.assertIn("return false;", guard)


    def test_controller_writes_go_through_guard(self):
        # Task 10.2: every BAR0, BAR4 and PCI config write passes the
        # HdaAccess guard (host-tested in tests/host_hda_access.cpp).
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
        self.assertEqual(sources["TGLDmic.cpp"].count("configWrite"), 2)
        guard = sources["TGLDmic.cpp"].split("bool TGLDmic::cfgWrite32(", 1)[1].split("// MSI fixed descriptor", 1)[0]
        self.assertEqual(guard.count("configWrite"), 2)
        self.assertEqual(guard.count("pciWriteAllowed("), 2)
        boot = sources["DspBoot.cpp"]
        self.assertIn("accessPolicy() == HdaAccess::Policy::Shared) {\n        pci->setBusMasterEnable(true)", boot)
    def test_msi_policy_and_fixed_descriptors(self):
        src = (KEXT / "TGLDmic.cpp").read_text()
        self.assertIn("if (msiCandidate) return msiService ? HdaAccess::Policy::Strict : HdaAccess::Policy::ReadOnly;", src)
        self.assertIn("!adlBootOnly && !msiService && !msiObserver) || ((adlService || msiService) && gate && timer)) registerService();", src)
        self.assertIn("tgldmicin=%d ignored on the MSI profile", src)
        cap = (KEXT / "Capture.cpp").read_text().split("bool TGLDmic::startService(", 1)[1].split("} else {", 1)[0]
        self.assertIn("msiSelect(false)", cap)
        self.assertNotIn("for (", cap)
        boot = (KEXT / "DspBoot.cpp").read_text()
        self.assertIn("HDA::SD_CTL_RUN | (msiService ? 0u : SD_CTL_INT_MASK)", boot)
        self.assertIn("PCI_DEVC_NSNPEN)) {\n            fail(\"MSI: DEVC no-snoop (NSNPEN) clear; DEVC not written\"", boot)
        # Task 10.4: the gating sequences moved to FailureIsolation.hpp
        # (host-tested in tests/host_failure_isolation.cpp); gating() calls them.
        gating = boot.split("void TGLDmic::gating(bool enable) {", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("FailureIsolation::gatingOff(r, gatingState)", gating)
        self.assertIn("FailureIsolation::gatingRestore(r, gatingState)", gating)
        fi = (KEXT / "FailureIsolation.hpp").read_text()
        restore = fi.split("template <class R> bool gatingRestore(R &r, Gating &g) {", 1)[1].split("\n}\n", 1)[0]
        self.assertEqual(restore.count("HdaAccess::restoreBits("), 3)
        self.assertNotIn("savedPgctl);", restore)
def re_store(line):
    """A raw volatile MMIO store in a TGLDmic.hpp helper."""
    return ("= v;" in line) and ("hda" in line or "dsp" in line)
if __name__ == "__main__":
    unittest.main()
