"""Package-local installation entry. Never launches the game."""
import json
import os
from pathlib import Path
import subprocess
import sys
from house.install import operate

if __name__ == "__main__":
    if os.name != "nt":
        sys.exit("Windows x64 required")
    running = subprocess.check_output(["tasklist.exe", "/FI", "IMAGENAME eq Mewgenics.exe", "/FO", "CSV", "/NH"])
    if b'mewgenics.exe' in running.lower():
        sys.exit("Exit Mewgenics before managing the installation")
    root = Path(__file__).resolve().parents[1]
    action, game, save = sys.argv[1:]
    data = Path(os.environ["LOCALAPPDATA"])/"AutoHouse"
    print(json.dumps(operate(root,Path(game).resolve(strict=True),action,save,data),ensure_ascii=False,indent=2))
