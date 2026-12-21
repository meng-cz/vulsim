#include "component/creator.hpp"
#include "errormsg.hpp"

#include <curses.h>

#include <algorithm>
#include <clocale>
#include <filesystem>
#include <iostream>
#include <optional>
#include <sstream>
#include <unistd.h>

namespace {

using namespace vulcomponent;
using std::string;
using std::vector;
namespace fs = std::filesystem;

constexpr int Escape = 27;
constexpr int Enter = '\n';

struct Terminal {
    Terminal() {
        if (!initscr()) throw VulException("Cannot initialize the terminal");
        cbreak();
        noecho();
        keypad(stdscr, true);
        set_escdelay(25);
        curs_set(0);
    }
    ~Terminal() { endwin(); }
};

void line(int row, int column, const string &text, bool selected = false) {
    if (row < 0 || row >= LINES || column < 0 || column >= COLS - 1) return;
    if (selected) attron(A_REVERSE);
    mvaddnstr(row, column, text.c_str(), COLS - column - 1);
    if (selected) attroff(A_REVERSE);
}

bool entered(int key) { return key == Enter || key == KEY_ENTER || key == '\r'; }

int selectRow(const string &title, const vector<string> &rows, int &selected, const string &help,
              const string &status = {}) {
    selected = std::clamp(selected, 0, std::max(0, static_cast<int>(rows.size()) - 1));
    for (;;) {
        erase();
        line(0, 1, title, true);
        const int visible = std::max(1, LINES - 6);
        const int first = std::max(0, selected - visible + 1);
        for (int i = first; i < std::min(first + visible, static_cast<int>(rows.size())); ++i)
            line(2 + i - first, 2, rows[i], i == selected);
        line(LINES - 3, 1, status);
        const auto split = help.find('\n');
        if (split == string::npos) {
            line(LINES - 1, 1, help);
        } else {
            line(LINES - 2, 1, help.substr(0, split));
            line(LINES - 1, 1, help.substr(split + 1));
        }
        refresh();
        switch (const int key = getch()) {
        case KEY_RESIZE: break;
        case KEY_UP: selected = std::max(0, selected - 1); break;
        case KEY_DOWN: selected = std::min(static_cast<int>(rows.size()) - 1, selected + 1); break;
        case KEY_HOME: selected = 0; break;
        case KEY_END: selected = static_cast<int>(rows.size()) - 1; break;
        default: return key;
        }
        selected = std::max(0, selected);
    }
}

size_t previousChar(const string &s, size_t position) {
    if (!position) return 0;
    do { --position; } while (position && (static_cast<unsigned char>(s[position]) & 0xc0) == 0x80);
    return position;
}

size_t nextChar(const string &s, size_t position) {
    if (position == s.size()) return position;
    do { ++position; } while (position < s.size() && (static_cast<unsigned char>(s[position]) & 0xc0) == 0x80);
    return position;
}

std::optional<string> editText(const string &title, string text, bool multiline = false, bool readonly = false) {
    vector<string> lines;
    size_t start = 0;
    while (true) {
        const auto end = text.find('\n', start);
        lines.push_back(text.substr(start, end == string::npos ? end : end - start));
        if (end == string::npos) break;
        start = end + 1;
    }
    size_t row = 0;
    size_t col = readonly ? 0 : lines.front().size();
    size_t top = 0;
    size_t left = 0;
    curs_set(readonly ? 0 : 1);
    auto finish = [&](std::optional<string> value) {
        curs_set(0);
        return value;
    };
    for (;;) {
        const size_t height = std::max(1, LINES - 4);
        const size_t width = std::max(1, COLS - 4);
        if (row < top) top = row;
        if (row >= top + height) top = row - height + 1;
        if (col < left) left = col;
        while (col >= left + width) left = nextChar(lines[row], left);

        erase();
        line(0, 1, title, true);
        for (size_t i = top; i < std::min(top + height, lines.size()); ++i)
            line(static_cast<int>(i - top) + 2, 2, lines[i].substr(std::min(left, lines[i].size())));
        line(LINES - 1, 1, readonly ? "Arrows: Scroll   Esc: Back" : "F2: Accept   Esc: Cancel");
        if (!readonly && LINES > 4 && COLS > 4)
            move(static_cast<int>(row - top) + 2, static_cast<int>(col - left) + 2);
        refresh();

        const int key = getch();
        auto &current = lines[row];
        if (key == Escape) return finish(std::nullopt);
        if (key == KEY_F(2) && !readonly) {
            string result;
            for (size_t i = 0; i < lines.size(); ++i) {
                if (i) result += '\n';
                result += lines[i];
            }
            return finish(std::move(result));
        }
        if (key == KEY_LEFT) col = previousChar(current, col);
        else if (key == KEY_RIGHT) col = nextChar(current, col);
        else if (key == KEY_HOME) col = 0;
        else if (key == KEY_END) col = current.size();
        else if (key == KEY_UP || key == KEY_DOWN || key == KEY_PPAGE || key == KEY_NPAGE) {
            if (key == KEY_UP && row > 0) --row;
            if (key == KEY_DOWN && row + 1 < lines.size()) ++row;
            if (key == KEY_PPAGE) row = row > height ? row - height : 0;
            if (key == KEY_NPAGE) row = std::min(row + height, lines.size() - 1);
            col = 0;
            left = 0;
        } else if (!readonly && (key == KEY_BACKSPACE || key == 127 || key == 8)) {
            if (col > 0) {
                const auto previous = previousChar(current, col);
                current.erase(previous, col - previous);
                col = previous;
            } else if (row > 0) {
                col = lines[row - 1].size();
                lines[row - 1] += current;
                lines.erase(lines.begin() + row);
                --row;
            }
        } else if (!readonly && key == KEY_DC) {
            if (col < current.size()) current.erase(col, nextChar(current, col) - col);
            else if (row + 1 < lines.size()) {
                current += lines[row + 1];
                lines.erase(lines.begin() + row + 1);
            }
        } else if (!readonly && entered(key)) {
            if (!multiline) return finish(current);
            auto tail = current.substr(col);
            current.erase(col);
            lines.insert(lines.begin() + row + 1, std::move(tail));
            ++row;
            col = 0;
        } else if (!readonly && key >= 32 && key <= 255 && key != 127) {
            current.insert(col++, 1, static_cast<char>(key));
        }
    }
}

void editValue(const string &label, string &value) {
    if (auto changed = editText(label, value)) value = std::move(*changed);
}

const char *portLabel(CreatorPortKind kind) {
    switch (kind) {
    case CreatorPortKind::Request: return "REQUEST";
    case CreatorPortKind::Service: return "SERVICE";
    case CreatorPortKind::Query: return "QUERY";
    case CreatorPortKind::AsyncEnq: return "ASYNCENQ";
    case CreatorPortKind::AsyncDeq: return "ASYNCDEQ";
    }
    return "";
}

bool editParameter(CreatorParameter &parameter) {
    auto draft = parameter;
    int selected = 0;
    for (;;) {
        const auto key = selectRow("Module parameter",
            {"Name: " + draft.name, "Default expression: " + draft.value}, selected,
            "Enter: Edit   F2: Accept   Esc: Cancel");
        if (key == Escape) return false;
        if (key == KEY_F(2)) {
            parameter = std::move(draft);
            return true;
        }
        if (entered(key)) {
            if (selected == 0) editValue("Parameter name", draft.name);
            else editValue("Parameter default expression", draft.value);
        }
    }
}

bool editArgument(CreatorArgument &argument) {
    auto draft = argument;
    int selected = 0;
    for (;;) {
        const auto key = selectRow("Transaction argument",
            {string("Direction: ") + (draft.response ? "RESP" : "ARG"),
             "Name: " + draft.name, "Type: " + draft.type}, selected,
            "Enter: Edit/toggle   F2: Accept   Esc: Cancel");
        if (key == Escape) return false;
        if (key == KEY_F(2)) {
            argument = std::move(draft);
            return true;
        }
        if (entered(key)) {
            if (selected == 0) draft.response = !draft.response;
            if (selected == 1) editValue("Argument name", draft.name);
            if (selected == 2) editValue("Argument type", draft.type);
        }
    }
}

bool editPort(CreatorPort &port) {
    auto draft = port;
    const bool query = draft.kind == CreatorPortKind::Query;
    const bool service = draft.kind == CreatorPortKind::Service;
    const bool transaction = !query && !draft.isAsync();
    const int first_arg = service ? 4 : 3;
    int selected = 0;
    for (;;) {
        vector<string> rows{"Name: " + draft.name};
        if (draft.isAsync()) {
            rows.push_back("Element type: " + draft.type);
            rows.push_back("Width: " + draft.width);
        } else if (query) {
            rows.push_back("Return type: " + draft.type);
        } else {
            rows.push_back(string("Handshake: ") + (draft.handshake ? "yes" : "no"));
            rows.push_back("Dimensions (comma separated): " + draft.dimensions);
            if (service) rows.push_back("Priority (optional): " + draft.priority);
            for (const auto &argument : draft.arguments)
                rows.push_back(string(argument.response ? "RESP " : "ARG ") + argument.type + " " + argument.name);
        }
        const auto key = selectRow(portLabel(draft.kind), rows, selected,
            !transaction ? "Enter: Edit   F2: Accept   Esc: Cancel"
                  : "Enter: Edit/toggle   A: Add arg   D: Delete arg   F2: Accept   Esc: Cancel");
        if (key == Escape) return false;
        if (key == KEY_F(2)) {
            port = std::move(draft);
            return true;
        }
        if (transaction && key == 'a') {
            CreatorArgument arg{false, "", "uint32_t"};
            if (editArgument(arg)) {
                draft.arguments.push_back(std::move(arg));
                selected = first_arg + static_cast<int>(draft.arguments.size()) - 1;
            }
        } else if (transaction && key == 'd' && selected >= first_arg) {
            draft.arguments.erase(draft.arguments.begin() + selected - first_arg);
        } else if (entered(key)) {
            if (selected == 0) editValue("Port name", draft.name);
            else if (query) editValue("Query return type", draft.type);
            else if (draft.isAsync() && selected == 1) editValue("Element type", draft.type);
            else if (draft.isAsync()) editValue("Elements per call", draft.width);
            else if (selected == 1) draft.handshake = !draft.handshake;
            else if (selected == 2) editValue("Dimensions, comma separated (blank for scalar)", draft.dimensions);
            else if (selected < first_arg) editValue("Service priority (blank for default)", draft.priority);
            else editArgument(draft.arguments[selected - first_arg]);
        }
    }
}

bool showPreview(const vector<TemplateFile> &files) {
    vector<string> names;
    for (const auto &file : files) names.push_back(file.path.generic_string());
    int selected = 0;
    for (;;) {
        const auto key = selectRow("Package preview", names, selected, "Enter: View file   F2: Create package   Esc: Back");
        if (key == Escape) return false;
        if (key == KEY_F(2)) return true;
        if (entered(key)) editText(names[selected], files[selected].text, true, true);
    }
}

std::optional<fs::path> wizard() {
    Terminal terminal;
    ComponentDraft draft;
    string output;
    string status;
    int selected = 0;
    constexpr int first_parameter = 4;
    for (;;) {
        vector<string> rows{
            "Module name: " + draft.module,
            "Output directory: " + (output.empty() ? (draft.module.empty() ? "<module name>" : draft.module) : output),
            string("Include RTL template: ") + (draft.rtl ? "yes" : "no"),
            "Edit header.uh"
        };
        for (const auto &param : draft.parameters) rows.push_back("PARAMETER " + param.name + " = " + param.value);
        const int first_port = static_cast<int>(rows.size());
        for (const auto &port : draft.ports) rows.push_back(string(portLabel(port.kind)) + " " + port.name);

        const auto key = selectRow("VUL component creator", rows, selected,
            "Enter: Edit   P: Parameter   R: Request   S: Service   Q: Query\nE: ASYNCENQ   X: ASYNCDEQ   D: Delete   F2: Preview   Esc: Quit", status);
        status.clear();
        if (key == Escape) return std::nullopt;
        if (key == KEY_F(2)) {
            try {
                const auto files = previewComponent(draft);
                if (!showPreview(files)) continue;
                const fs::path target(output.empty() ? draft.module : output);
                writeComponent(target, files);
                return fs::absolute(target);
            } catch (const std::exception &error) {
                status = "Edit the draft and preview again";
                editText("Cannot create component", error.what(), true, true);
            }
        } else if (key == 'p') {
            CreatorParameter parameter{"", "0"};
            if (editParameter(parameter)) draft.parameters.push_back(std::move(parameter));
        } else if (key == 'r' || key == 's' || key == 'q' || key == 'e' || key == 'x') {
            CreatorPort port;
            switch (key) {
            case 's': port.kind = CreatorPortKind::Service; break;
            case 'q': port.kind = CreatorPortKind::Query; break;
            case 'e': port.kind = CreatorPortKind::AsyncEnq; break;
            case 'x': port.kind = CreatorPortKind::AsyncDeq; break;
            default: port.kind = CreatorPortKind::Request;
            }
            if (port.kind == CreatorPortKind::Query || port.isAsync()) port.type = "uint32_t";
            if (port.isAsync()) port.width = "1";
            if (editPort(port)) draft.ports.push_back(std::move(port));
        } else if (key == 'd' && selected >= first_parameter) {
            if (selected < first_port) draft.parameters.erase(draft.parameters.begin() + selected - first_parameter);
            else draft.ports.erase(draft.ports.begin() + selected - first_port);
        } else if (entered(key)) {
            if (selected == 0) editValue("Module name", draft.module);
            else if (selected == 1) editValue("Output directory (parent must exist)", output);
            else if (selected == 2) draft.rtl = !draft.rtl;
            else if (selected == 3) {
                if (auto header = editText("header.uh", draft.header, true)) draft.header = std::move(*header);
            } else if (selected < first_port) editParameter(draft.parameters[selected - first_parameter]);
            else editPort(draft.ports[selected - first_port]);
        }
    }
}

} // namespace

int main(int argc, char *argv[]) {
    if (argc == 2 && (string(argv[1]) == "-h" || string(argv[1]) == "--help")) {
        std::cout << "Usage: vul-comp-creater\nCreate a VUL component template in an interactive terminal.\n";
        return 0;
    }
    if (argc != 1 || !isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        std::cerr << "vul-comp-creater requires an interactive terminal. Use --help for usage.\n";
        return 1;
    }
    std::setlocale(LC_CTYPE, "");
    try {
        if (const auto output = wizard())
            std::cout << "Created component in " << output->string() << "\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
