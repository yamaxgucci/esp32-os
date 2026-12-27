# ESIM

A consumer eSIM card (eUICC, GSMA SGP.22) in software, for trying an LPA or an
SM-DP+ without buying a card.  **A test card**: open SGP.26 certificates, no
operator's server takes it, and a profile in it is kept, not run.

```
esim                     the screen: EID, profiles, enable, disable, delete
esim wire                the same, and the console's cable is the card's
esim list | check        profiles; are the packages whole, what memory it takes
esim enable N | disable N | delete N
en | ru, idle=SEC
```

The files are in `C:\ESIM`; `IDENT.DAT` comes from `tools/esim/mkident.py`.  The
PC's end of the cable is `tools/esim/bridge.py`, the whole check
`tools/esim/e2e.py`.  How it works, what was checked and what it is not:
[`docs/20-esim.md`](../../docs/20-esim.md).

The card itself is [`apps/common/euicc`](../common/euicc/eu_card.h) and knows
nothing of the system it runs in.  `ESIM.AXE` is for an ESP32-S3 with external
memory, `ESIM32.AXE` for a plain ESP32.
