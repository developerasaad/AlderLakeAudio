# Architecture

The laptop has two separate audio paths. The Realtek ALC256 handles the
speakers, headphone jack and headset microphone. The internal digital
microphone is connected to the Intel Smart Sound DSP instead.

## Analog audio

AppleALC patches AppleHDA and provides the custom ALC256 layout 200. The
controller patch already exists upstream; the project changes the codec
resources and reduces the build to the supported configuration. AppleHDA
remains responsible for the analog audio devices and switching between the
speakers and headphone jack.

## Internal microphone

TGLDmic is adapted from TGLDmic-Enhanced, which already supports an Alder Lake
DSP on the Acer Aspire 5. This project uses the hardware profile for the MSI
Modern 14 C12MO. TGLDmic boots the Intel SOF firmware and configures DSP capture.
The HAL plug-in exposes the captured audio as a separate CoreAudio input.
An AppleALC layout does not configure this DSP capture path.

## Input switching

AppleHDA and TGLDmic expose separate inputs. AudioService selects which one
macOS uses by default; the actual audio still comes from the respective driver.

AudioService runs in the login session. Its jack observer listens to the
combined AppleHDA output only as an event trigger, reads only GET_PIN_SENSE and
related GET diagnostics through AppleALC's user client, and applies a bounded
microphone-pin recheck. A debounced state passes directly in memory to the
routing controller. The controller changes only the CoreAudio default input.
It does not use a state file, Darwin notification, IPC, audio stream, vendor
coefficient write, microphone capture loop, output default, or data-source
write.

Input routing is based only on the codec's pin-sense responses for the
headphone pin (0x21) and the headset-microphone pin (0x19). When both report
presence, the headset microphone is selected. When only the headphone pin
reports presence, including after the microphone-pin recheck, the internal
microphone stays selected. AudioService does not identify the accessory type
or its CTIA/OMTP wiring, so the selected input depends on how a given accessory
drives these two pins.
