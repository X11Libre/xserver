# VKMS KMS smoke-test CI

This workflow exercises the kernel DRM/KMS interface independently of any
Xserver HDR or IRIS functionality.

The job loads the kernel `vkms` driver and uses `modetest` to enumerate the
virtual connector, encoders, CRTCs and planes. It then runs a legacy
vblank-synchronized pageflip test and an atomic modeset with repeated primary
plane updates. The atomic path explicitly supplies a real plane; without one,
`modetest` does not program the requested mode in its atomic path.

VKMS is a virtual display driver. This test does not validate GPU rendering,
EGL DMA-BUF import, format/modifier compatibility, or native-fence
interoperability.

The workflow runs for changes to the modesetting driver and to its own
workflow, script, and documentation. Diagnostics are uploaded even on
failure.
