"""Reproduce a pinned TonTon Mac host and emit its per-title engine settings."""
import argparse
import json
from pathlib import Path
import subprocess

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
HOSTS = {
    "samurai": ("04a9c7efb02c6b0b0b2bbf199019a4e02f5cddf7", ("0100B0701AA78000",)),
    "vn": ("e30702d96b4e03573d5e380e3ba9df175f1af70d", ("010023301E41C000", "010070E022546000")),
}


def legacy_overlay():
    source = (ROOT / "dm/host/front_mac_touchpad.h").read_text()
    # Both pinned front ends predate the modal-input helpers.
    for current, legacy in (
        ("g_in.kbd_on", "g_input_on"),
        ("input_modal_begin();", "input_release();"),
        ("err_dialog_run(touchpad_quit_alert(), g_win)", "[touchpad_quit_alert() runModal]"),
        ("input_modal_end();", "if (g_win.isKeyWindow) input_resume();"),
    ):
        if source.count(current) != 1:
            raise ValueError(f"Review the legacy overlay adapter for {current}")
        source = source.replace(current, legacy)
    return source


def prepare(name, target):
    commit, titles = HOSTS[name]
    overlay = legacy_overlay()
    layout = (ROOT / "dm/host/front_mac_touchpad_layout.h").read_bytes()
    patch = HERE / (name + ".patch")
    target.mkdir(parents=True, exist_ok=False)
    subprocess.run(["git", "clone", "-q", "--local", "--no-checkout", ROOT, target], check=True)
    git = ["git", "-C", target]
    subprocess.run([*git, "checkout", "-q", "--detach", commit], check=True)
    subprocess.run([*git, "apply", patch], check=True)
    (target / "dm/host/front_mac_touchpad.h").write_text(overlay)
    (target / "dm/host/front_mac_touchpad_layout.h").write_bytes(layout)
    # Use the same revision function as the bundle packer. Keep the base HEAD
    # so TonTon can compare the actual graphics chain for this title.
    stamp, revision = subprocess.check_output([
        "python3", "-B", "-c", "import sys; sys.path.insert(0, 'dm/mac'); import pack_app; "
        "print(pack_app.source_commit(), pack_app.host_revision())"
    ], cwd=target, text=True).split()
    if stamp != commit[:12] + "+dirty":
        raise ValueError(f"Unexpected engine revision {stamp}")
    engine = dict(path=str(target), commit=commit, hostRevision=revision)
    return {title: {"engine": engine} for title in titles}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", choices=HOSTS)
    parser.add_argument("destination", type=Path, help="New directory outside this checkout")
    args = parser.parse_args()
    destination = args.destination.expanduser().resolve()
    if destination == ROOT or ROOT in destination.parents:
        parser.error("The engine directory must be outside this checkout")
    print(json.dumps(prepare(args.host, destination), indent=2))
