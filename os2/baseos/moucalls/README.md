<!-- Public domain. No rights reserved. Wholly AI-authored. -->

# MOUCALLS.DLL

Mouse (Mou*).

- IBM source: Unknown.
- Evidence: export ordinals in `tools/binary/data/os2imports.json`; the LX
  entry table of MOUCALLS.DLL has not been checked.
- In Warp 4.52: Not verified. Assumed forwarder only, to DOSCALLS/DOSCALL1,
  like KBDCALLS and VIOCALLS.
- In 2ine: Forwarder only. Implemented in
  `os2/baseos/doscalls/doscall1/mou.c` (DOSCALLS 725–737), which reads the
  host terminal's mouse reports.
- Exports: `moucalls.def`.
