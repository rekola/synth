# Windows hardware and release checks

- Exercise WASAPI playback, capture and headless operation with real devices at their negotiated mix rates. Test WinMM input and output, capture the port names of each Launchpad model and extend modelFromDeviceName() for missing variants.
- Install a release on a clean Windows machine. Verify shortcuts, songs, runtime DLLs and uninstall. Check the optional SoundFont and SOFA file when included, and verify the release signature when signing is configured.
- Consider MSIX or winget distribution after installer validation.
