# version.mk -- single source of truth for the idealpc version.
# Policy: bump when a testable public release is made. raise the patch level at
# least. raise the minor level (and reset the patch to 0) for a big change, a
# big feature drop, or one that breaks the config file format.
# A release tags the commit as v$(IDEALPC_VER).
IDEALPC_VER := 1.47.13
