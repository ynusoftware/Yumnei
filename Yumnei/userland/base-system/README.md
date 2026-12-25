# Yumnei base-system

The root filesystem builder now stages the V2.1 identity, hostname, welcome
message, root profile, Yumnei-specific `/exf` and `/ess` paths, package
database, repository configuration, and init contract.

The target startup order is firmware/GRUB -> x86-64 kernel -> mounted root ->
`/exf/init` (PID 1) -> device/pseudo-filesystem setup -> login -> `/exf/sh`.
The current x86-64 image is still a Multiboot2 bootstrap smoke test. There is
not yet a usable x86-64 process loader, TTY, VFS root mount, or init execution
path, so no placeholder shell script is installed as if it were executable.


## Native username prompt

The current x86-64 bootstrap asks for `user:` after mounting the ext2 root.
It checks the entered name against the first field of `/etc/passwd`, then
uses that name in the shell prompt and `whoami`. The generated image currently
contains only the `root` account.

This is username selection, not secure authentication: password verification,
per-user permissions, home-directory switching for arbitrary accounts, and
session isolation are not implemented yet. Do not treat this prompt as a
security boundary.
