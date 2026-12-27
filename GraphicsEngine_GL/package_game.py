import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

checking = sys.argv[1:2] == ["--check"]
staging = sys.argv[1:2] == ["--stage"]
if staging:
    root, build = map(Path, sys.argv[2:4])
    names = sys.argv[4:]
elif checking:
    root = Path(sys.argv[2])
    names = sys.argv[3:]
else:
    root, binary, deploy, build = map(Path, sys.argv[1:5])
    names = sys.argv[5:]
root = root.resolve()
if not names:
    sys.exit("GE_PLAY_FILES és buit.")
if not checking and root == build.resolve():
    sys.exit("Els directoris de compilació de Play i Editor han de ser diferents.")


def resources():
    selected = set()
    for name in names:
        rel = Path(name)
        src = root / rel
        if rel.is_absolute() or not rel.parts or ".." in rel.parts:
            sys.exit(f"Ruta relativa incorrecta: {name}")
        if not src.exists() or src.resolve() != src or (not checking and (src == build.resolve() or src in build.resolve().parents)):
            sys.exit(f"Revisa GE_PLAY_FILES. Ruta absent o no admesa: {src}")
        if any(other == rel or other in rel.parents or rel in other.parents for other in selected):
            sys.exit(f"Rutes duplicades o solapades a GE_PLAY_FILES: {rel}")
        selected.add(rel)
        if src.is_dir():
            for child in src.rglob("*"):
                if child.is_symlink() or not (child.is_file() or child.is_dir()):
                    sys.exit(f"Recurs especial o enllaç no admès: {child}")
        elif not src.is_file():
            sys.exit(f"Fitxer no admès: {src}")
        print(f"{src} -> {rel}", flush=True)
        yield src, rel


def stage(src, dst):
    # Keep existing local files. Links share the original resources.
    if dst.is_symlink():
        if dst.resolve() != src:
            sys.exit(f"Enllaç inesperat a {dst}. Revisa la destinació.")
        return
    if src.is_dir():
        dst.mkdir(exist_ok=True)
        for child in src.iterdir():
            stage(child, dst / child.name)
    elif not dst.exists():
        dst.symlink_to(src)
    elif not dst.is_file():
        sys.exit(f"S'esperava un fitxer a {dst}")
    else:
        import filecmp
        if not filecmp.cmp(src, dst, shallow=False):
            print(f"Avís: conservo la còpia local diferent de {dst}", file=sys.stderr)


if staging:
    build = build.resolve()
    if root in build.parents or build in root.parents:
        sys.exit("Play i Editor han d'estar en carpetes independents.")
    for name in names:
        rel = Path(name)
        if rel.is_absolute() or not rel.parts or ".." in rel.parts:
            sys.exit(f"Ruta incorrecta: {name}")
        src = root / rel
        if not src.exists():
            print(f"Avís: falta {src}", file=sys.stderr)
            continue
        if src.resolve() != src or any(f.is_symlink() for f in src.rglob("*")):
            sys.exit(f"Revisa els enllaços a {src}")
        dest = build / rel
        if dest.parent.resolve() != dest.parent:
            sys.exit(f"Directori de destí redirigit: {dest.parent}")
        dest.parent.mkdir(parents=True, exist_ok=True)
        if not dest.exists() and not dest.is_symlink():
            dest.symlink_to(src)
        else:
            stage(src, dest)
    ui = build / "Assets/testUI.rml"
    if not ui.is_file():
        print(f"Avís: no es troba {ui}. Revisa el nom i les majúscules a {root}/Assets.", file=sys.stderr)
    else:
        print(f"UI: {ui} -> {ui.resolve()}")
    sys.exit(0)

entries = list(resources())
if checking:
    print("Rutes correctes. Cal comprovar les dependències del món dins del joc.")
    sys.exit(0)
if not deploy.is_file() or not os.access(deploy, os.X_OK):
    sys.exit("Cal linuxdeploy executable. Configura -DLINUXDEPLOY=/ruta/absoluta/linuxdeploy i recarrega CMake.")

output = build / "GraphicsEngine_GL.AppImage"
with tempfile.TemporaryDirectory(dir=build) as temp:
    tmp = Path(temp)
    app = tmp / "AppDir"
    data = app / "usr/share/game"
    data.mkdir(parents=True)
    for src, rel in entries:
        dest = data / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        if src.is_dir():
            shutil.copytree(src, dest)
        else:
            shutil.copy2(src, dest)
    launcher = tmp / "AppRun"
    launcher.write_text("""#!/bin/sh
set -eu
base=$(dirname "$(readlink -f "$0")")
cd "$base/usr/share/game"
exec "$base/usr/bin/GraphicsEngine_GL" "$@"
""")
    launcher.chmod(0o755)
    desktop = tmp / "GraphicsEngine_GL.desktop"
    desktop.write_text("""[Desktop Entry]
Type=Application
Name=GraphicsEngine GL
Exec=GraphicsEngine_GL
Icon=GraphicsEngine_GL
Categories=Game;
Terminal=false
""")
    icon = tmp / "GraphicsEngine_GL.svg"
    icon.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128"><rect width="128" height="128" rx="26" fill="#17283c"/><path d="M43 28L103 64 43 100Z" fill="#67e4bd"/></svg>')
    result = tmp / output.name
    subprocess.run([str(deploy), "--appdir", str(app), "--executable", str(binary),
                    "--desktop-file", str(desktop), "--icon-file", str(icon),
                    "--custom-apprun", str(launcher), "--output", "appimage"],
                   cwd=tmp, env=dict(os.environ, OUTPUT=str(result)), check=True)
    if not result.is_file() or result.stat().st_size == 0:
        sys.exit("linuxdeploy no ha generat cap AppImage vàlida.")
    result.chmod(0o755)
    result.replace(output)
    print(output)
