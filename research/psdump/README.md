# psdump (research, not for everyday use)

A read-only Magic Lantern module for the EOS 5D Mark II 2.1.2 that writes Canon's picture style properties to `ML/LOGS/` whenever one changes (`PSx_n.BIN`, `PSDUMP.LOG`). It never changes a setting. It calls the firmware's property getter at 0xFF85F344 directly, so it is for 2.1.2 only. Build by copying this directory into a Magic Lantern tree as `modules/psdump` and running `make`; load it with an empty `ML/SETTINGS/psdump.en`. Findings: README, "The ceiling", and `research/jpcore_5d2.md`.
