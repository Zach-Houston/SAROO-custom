# Sega boot code (not included)

`sysid.S` embeds ten small binaries from Sega's Saturn SDK into the cartridge's boot header:
`sys_sec.bin` (the security code), `sys_are*.bin` (one area code per region) and `sys_init.bin`.
A Saturn won't boot the cartridge without them, but they are Sega's code, so this repository
doesn't carry them.

To build `ssfirm.bin`, copy them into this folder from upstream SAROO:
<https://github.com/tpunix/SAROO/tree/master/Firm_Saturn/sega>

```
sys_area.bin  sys_areb.bin  sys_aree.bin  sys_arej.bin  sys_arek.bin
sys_arel.bin  sys_aret.bin  sys_areu.bin  sys_init.bin  sys_sec.bin
```

They're listed in the top-level `.gitignore`, so they stay local.
