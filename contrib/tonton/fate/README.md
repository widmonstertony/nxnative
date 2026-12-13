# TonTon Mac hosts for Fate

The three Mac builds use two older engines. The Samurai Remnant build needs
its existing NVN shader chain. The two remasters use OpenGL. Each patch
backports the host and packaging changes to its matching base. The touch
overlay and layout come from this checkout, with the older input and
modal-dialog API substituted during preparation.

From a full clone, choose new directories outside this checkout and run

```sh
python3 contrib/tonton/fate/prepare.py samurai ../fate-samurai-host
python3 contrib/tonton/fate/prepare.py vn ../fate-vn-host
```

| Host | Title ID | Base |
| --- | --- | --- |
| Samurai Remnant | 0100B0701AA78000 | 04a9c7efb02c |
| Remasters | 010023301E41C000, 010070E022546000 | e30702d96b4e |

Each command prepares a separate local clone and prints the per-title
`engine` fields for TonTon. The detached base and uncommitted patches are
intentional. The Mac packer records the base commit plus the host revision
computed from the patched sources. TonTon compares the installed bundle
with that engine and, for NVN, its shader chain.

For a local build, merge only the printed `engine` object into the
corresponding existing title entry in `local-mac-builds.json`. Keep the
original source, profile, work and output paths. A changed host requires
a real rebuild. Never edit the version stamps on the installed app to
make it appear current.

Preparation does not install apps, change the live configuration or access
game files, shader caches or saves. The original game inputs and any
separate title profiles are still required to build.
