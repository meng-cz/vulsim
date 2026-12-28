"""Record the complete text handed to each read-only viewer, including off-screen lines."""
import json
from pathlib import Path
import runpy
import sys

record = Path(sys.argv[1])
sys.argv = sys.argv[2:]
sys.path.insert(0, str(Path(sys.argv[0]).parent))
import vulcomp_wizard

edit_text = vulcomp_wizard.edit_text


def observe(screen, title, text, **options):
    if options.get("readonly"):
        with record.open("a") as output:
            print(json.dumps([title, text]), file=output)
    return edit_text(screen, title, text, **options)


vulcomp_wizard.edit_text = observe
runpy.run_path(sys.argv[0], run_name="__main__")
