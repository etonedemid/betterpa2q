# Cameras

- **Cameras (in progress):** [`pa2q-camtest.c`](../device/pa2q-camtest.c) loads
  the vendor camera HAL (Qualcomm CamX, `camera.qcom.so`, HAL3) in the
  vendor chroot, without Android's camera provider or camera service.
  [`pa2q-binder-shim.c`](../device/pa2q-binder-shim.c) gives it the binder
  services it looks up (a private binderfs, Android's servicemanager; the
  shim answers the property and SELinux calls). The CDSP has to run
  (`remoteproc2`, firmware from `apnhlos`). The rear camera (0) gets through
  stream configuration, then crashes in Samsung's phase-detect autofocus
  library (a null `pGetMetadata` callback); camera 1 aborts with "FORTIFY:
  fwrite: null FILE*". No frame yet.
