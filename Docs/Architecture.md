# Architecture

AppleALC patches AppleHDA and exposes the verified analog ALC256 layout.
AppleHDA remains responsible for analog device state and native speaker versus
headphone output switching. TGLDmic owns SOF boot, DSP DMA capture, and the
CoreAudio HAL input device.

AudioService runs in the login session. Its jack observer listens to the
combined AppleHDA output only as an event trigger, reads only GET_PIN_SENSE and
related GET diagnostics through AppleALC's user client, and applies a bounded
microphone-pin recheck. A debounced state passes directly in memory to the
routing controller. The controller changes only the CoreAudio default input.
It does not use a state file, Darwin notification, IPC, audio stream, vendor
coefficient write, microphone capture loop, output default, or data-source
write.
