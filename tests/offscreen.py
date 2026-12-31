"""Private player files and a background SDL display for the Grenville test driver."""
import os
from pathlib import Path
import sys


def preferences(home):
    base = Path(home)
    if sys.platform == "darwin":
        base = base / "Library/Application Support"
    return base / "Grenville/GazNotIncluded"


def environment(home):
    home = Path(home).resolve()
    home.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, FW_ASSET_CACHE=str(home / "cache"), HOME=str(home), XDG_DATA_HOME=str(home), XDG_CONFIG_HOME=str(home),
               SDL_AUDIO_DRIVER="dummy", FW_TEST_OFFSCREEN="1", DHOP="0")
    if sys.platform == "darwin":
        # SDL uses Cocoa's Application Support directory. Metal still needs
        # Cocoa for offscreen rendering, even though the window stays hidden.
        env.pop("SDL_VIDEO_DRIVER", None)
        env.pop("SDL_VIDEODRIVER", None)
        env.update(CFFIXED_USER_HOME=str(home), SDL_MAC_BACKGROUND_APP="1")
    else:
        env["SDL_VIDEO_DRIVER"] = "offscreen"
    return env
