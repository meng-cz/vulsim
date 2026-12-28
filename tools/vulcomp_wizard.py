"""Terminal editor for vulcomp new --interactive. Loaded only on explicit request."""
import copy
from contextlib import suppress
from pathlib import Path
import sys
import unicodedata

from vulcomp_common import Failure
from vulcomp_new import Argument, Draft, Parameter, Port, preview, publish

try:
    import curses
except ImportError:
    curses = None


ESC = "\x1b"
PORT_KEYS = {"r": "REQUEST", "s": "SERVICE", "q": "QUERY", "e": "ASYNCENQ", "x": "ASYNCDEQ"}
MAIN_HELP = ("Enter: Edit   P: Parameter   R: Request   S: Service   Q: Query\n"
             "E: ASYNCENQ   X: ASYNCDEQ   D: Delete   F2: Preview   Esc: Quit")


def _width(char):
    if unicodedata.combining(char):
        return 0
    return 2 if unicodedata.east_asian_width(char) in ("F", "W") else 1


def _line(screen, row, column, text, highlight=False):
    height, width = screen.getmaxyx()
    if not 0 <= row < height or column >= width - 1:
        return
    remaining = width - column - 1
    for i, char in enumerate(text):
        remaining -= _width(char)
        if remaining < 0:
            text = text[:i]
            break
    screen.addstr(row, column, text, curses.A_REVERSE if highlight else 0)


def _key(screen):
    key = screen.get_wch()
    if key in ("\r", curses.KEY_ENTER):
        return "\n"
    return key


def _select(screen, title, rows, selected, help_text, status=""):
    while True:
        selected = min(max(0, selected), len(rows) - 1)
        height = screen.getmaxyx()[0]
        visible = max(1, height - 6)
        first = max(0, selected - visible + 1)
        screen.erase()
        _line(screen, 0, 1, title, True)
        for i in range(first, min(first + visible, len(rows))):
            _line(screen, 2 + i - first, 2, rows[i], i == selected)
        _line(screen, height - 3, 1, status)
        for i, hint in enumerate(reversed(help_text.splitlines())):
            _line(screen, height - 1 - i, 1, hint)
        screen.refresh()
        key = _key(screen)
        if key == curses.KEY_UP:
            selected -= 1
        elif key == curses.KEY_DOWN:
            selected += 1
        elif key == curses.KEY_HOME:
            selected = 0
        elif key == curses.KEY_END:
            selected = len(rows) - 1
        elif key != curses.KEY_RESIZE:
            return selected, key.lower() if isinstance(key, str) else key


def _cursor(visible):
    # Some terminals do not support changing cursor visibility.
    with suppress(curses.error):
        curses.curs_set(int(visible))


def edit_text(screen, title, text, *, multiline=False, readonly=False):
    """Return the original text on Esc, including for multiline edits."""
    lines = text.split("\n")
    row = top = left = 0
    col = 0 if readonly else len(lines[0])
    _cursor(not readonly)
    try:
        while True:
            rows, cols = screen.getmaxyx()
            height, width = max(1, rows - 4), max(1, cols - 4)
            top = max(row - height + 1, min(row, top))
            current = lines[row]
            left = min(left, col)
            offset = sum(map(_width, current[left:col]))
            while offset >= width:
                offset -= _width(current[left])
                left += 1

            screen.erase()
            _line(screen, 0, 1, title, True)
            for i, line in enumerate(lines[top:top + height]):
                _line(screen, i + 2, 2, line[left:])
            _line(screen, rows - 1, 1, "Arrows: Scroll   Esc: Back" if readonly else "F2: Accept   Esc: Cancel")
            if not readonly and rows > 4 and cols > 4:
                screen.move(row - top + 2, offset + 2)
            screen.refresh()
            key = _key(screen)
            if key == ESC:
                return text
            if key == curses.KEY_LEFT:
                col = max(0, col - 1)
            elif key == curses.KEY_RIGHT:
                col = min(len(current), col + 1)
            elif key == curses.KEY_HOME:
                col = 0
            elif key == curses.KEY_END:
                col = len(current)
            elif key in (curses.KEY_UP, curses.KEY_DOWN, curses.KEY_PPAGE, curses.KEY_NPAGE):
                step = height if key in (curses.KEY_PPAGE, curses.KEY_NPAGE) else 1
                row += -step if key in (curses.KEY_UP, curses.KEY_PPAGE) else step
                row = min(len(lines) - 1, max(0, row))
                col = 0
            elif readonly:
                continue
            elif key == curses.KEY_F2 or (key == "\n" and not multiline):
                return "\n".join(lines)
            elif key in (curses.KEY_BACKSPACE, "\x7f", "\b"):
                if col:
                    lines[row] = current[:col - 1] + current[col:]
                    col -= 1
                elif row:
                    row -= 1
                    col = len(lines[row])
                    lines[row] += lines.pop(row + 1)
            elif key == curses.KEY_DC:
                if col < len(current):
                    lines[row] = current[:col] + current[col + 1:]
                elif row + 1 < len(lines):
                    lines[row] += lines.pop(row + 1)
            elif key == "\n":
                lines[row:row + 1] = [current[:col], current[col:]]
                row += 1
                col = 0
            elif isinstance(key, str) and key.isprintable():
                lines[row] = current[:col] + key + current[col:]
                col += 1
    finally:
        _cursor(False)


def _fields(item):
    """Form rows in keyboard order: attribute, label, and edit prompt (None toggles)."""
    if isinstance(item, Parameter):
        return "Module parameter", [("name", "Name", "Parameter name"),
                                    ("value", "Default expression", "Parameter default expression")]
    if isinstance(item, Argument):
        return "Transaction argument", [("response", "Direction", None),
                                        ("name", "Name", "Argument name"),
                                        ("type", "Type", "Argument type")]
    fields = [("name", "Name", "Port name")]
    if item.kind == "QUERY":
        fields.append(("type", "Return type", "Query return type"))
    elif item.kind in ("ASYNCENQ", "ASYNCDEQ"):
        fields.extend([("type", "Element type", "Element type"),
                       ("width", "Width", "Elements per call")])
    else:
        fields.extend([("handshake", "Handshake", None),
                       ("dimensions", "Dimensions (comma separated)", "Dimensions, comma separated (blank for scalar)")])
        if item.kind == "SERVICE":
            fields.append(("priority", "Priority (optional)", "Service priority (blank for default)"))
    return item.kind, fields


def _display(item, attr):
    value = getattr(item, attr)
    if attr == "response":
        return "RESP" if value else "ARG"
    if attr == "handshake":
        return "yes" if value else "no"
    return value


def _form(screen, original):
    item = copy.deepcopy(original)
    title, fields = _fields(item)
    transaction = title in ("REQUEST", "SERVICE")
    help_text = "Enter: Edit/toggle   " + ("A: Add arg   D: Delete arg   " if transaction else "")
    selected = 0
    while True:
        rows = [f"{label}: {_display(item, attr)}" for attr, label, _ in fields]
        if transaction:
            rows.extend(f"{_display(arg, 'response')} {arg.type} {arg.name}" for arg in item.arguments)
        selected, key = _select(screen, title, rows, selected, help_text + "F2: Accept   Esc: Cancel")
        index = selected - len(fields)
        if key == ESC:
            return None
        if key == curses.KEY_F2:
            return item
        if transaction and key == "a":
            arg = _form(screen, Argument())
            if arg:
                item.arguments.append(arg)
                selected = len(rows)
        elif transaction and key == "d" and index >= 0:
            del item.arguments[index]
        elif key == "\n":
            if index >= 0:
                arg = _form(screen, item.arguments[index])
                if arg:
                    item.arguments[index] = arg
            else:
                attr, _, prompt = fields[selected]
                value = getattr(item, attr)
                setattr(item, attr, edit_text(screen, prompt, value) if prompt else not value)


def _confirm(screen, files):
    names = list(files)
    selected = 0
    while True:
        selected, key = _select(screen, "Package preview", names, selected,
                                "Enter: View file   F2: Create package   Esc: Back")
        if key == ESC:
            return False
        if key == curses.KEY_F2:
            return True
        if key == "\n":
            name = names[selected]
            edit_text(screen, name, files[name], readonly=True)


def _run(screen, args, core):
    curses.set_escdelay(25)
    _cursor(False)
    draft = Draft(args.name or "")
    output = str(args.out) if args.out else ""
    selected = 0
    status = ""
    while True:
        rows = ["Module name: " + draft.module,
                "Output directory: " + (output or draft.module or "<module name>"),
                "Include RTL template: " + ("yes" if draft.rtl else "no"),
                "Edit header.uh"]
        rows.extend(f"PARAMETER {p.name} = {p.value}" for p in draft.parameters)
        first_port = len(rows)
        rows.extend(f"{p.kind} {p.name}" for p in draft.ports)
        selected, key = _select(screen, "VUL component creator", rows, selected, MAIN_HELP, status)
        status = ""
        if key == ESC:
            return None
        if key == curses.KEY_F2:
            try:
                files = preview(args, draft, core)
                if _confirm(screen, files):
                    dest = Path(output or draft.module)
                    publish(dest, files)
                    return dest.absolute()
            except (Failure, ValueError, OSError) as error:
                edit_text(screen, "Cannot create component", str(error), readonly=True)
                status = "Edit the draft and preview again"
        elif key == "p" or key in PORT_KEYS:
            item = _form(screen, Parameter() if key == "p" else Port(PORT_KEYS[key]))
            if item:
                items = draft.parameters if key == "p" else draft.ports
                items.append(item)
        elif selected >= 4 and key in ("d", "\n"):
            items, index = ((draft.parameters, selected - 4) if selected < first_port else
                            (draft.ports, selected - first_port))
            if key == "d":
                del items[index]
            else:
                item = _form(screen, items[index])
                if item:
                    items[index] = item
        elif key == "\n":
            if selected == 0:
                draft.module = edit_text(screen, "Module name", draft.module)
            elif selected == 1:
                output = edit_text(screen, "Output directory (parent must exist)", output)
            elif selected == 2:
                draft.rtl = not draft.rtl
            elif selected == 3:
                draft.header = edit_text(screen, "header.uh", draft.header, multiline=True)


def wizard(args, core):
    if not sys.stdin.isatty() or not sys.stdout.isatty():
        raise Failure("E_ARG", "vulcomp new --interactive requires an interactive terminal (TTY)")
    if curses is None:
        raise Failure("E_ARG", "vulcomp new --interactive requires the Python curses module")
    try:
        return curses.wrapper(_run, args, core)
    except curses.error as error:
        raise Failure("E_ARG", f"Cannot use interactive terminal: {error}") from None
    except KeyboardInterrupt:
        raise Failure("E_ARG", "Component creation interrupted") from None
