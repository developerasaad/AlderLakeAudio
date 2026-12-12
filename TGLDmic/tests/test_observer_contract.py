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
        # Task 8.6: the only non-Acer way past the observer return is the
        # opted-in MSI service, which requires a matched MSI board.
        self.assertIn("if (!adlBootOnly && !msiService)", observer)
        self.assertIn('msiService = msiCandidate && bootArg("-tgldmicmsisvc")', observer)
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


if __name__ == "__main__":
    unittest.main()
