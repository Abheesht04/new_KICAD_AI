"""Compatibility entrypoint for the consolidated root-oracle regression suite."""
import runpy
from pathlib import Path

if __name__ == "__main__":
    runpy.run_path(str(Path(__file__).resolve().parents[1] / "test_r5_drc.py"), run_name="__main__")
