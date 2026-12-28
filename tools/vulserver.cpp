#include "build_host.hpp"
#include <json/json.hpp>

#include <algorithm>
#include <cstdio>
#include <fcntl.h>
#include <iostream>
#include <unistd.h>

namespace {
using Json = nlohmann::json;
using std::string;

Json parse(const string &line) {
    if (line.find('\0') != string::npos) throw std::invalid_argument("Unexpected NUL in request");
    std::vector<std::set<string>> keys;
    return Json::parse(line, [&](int, Json::parse_event_t event, Json &value) {
        using Event = Json::parse_event_t;
        if (event == Event::object_start) keys.emplace_back();
        if (event == Event::object_end) keys.pop_back();
        if (event == Event::key && !keys.back().insert(value.get<string>()).second)
            throw std::invalid_argument("Duplicate request key " + value.dump());
        if (value.is_string() && value.get_ref<const string &>().find('\0') != string::npos)
            throw std::invalid_argument("Unexpected NUL in request field");
        return true;
    });
}

void fields(const Json &request, std::initializer_list<std::string_view> allowed) {
    for (const auto &[name, value] : request.items()) {
        if (name != "op" && std::find(allowed.begin(), allowed.end(), name) == allowed.end())
            throw std::invalid_argument("Unknown request field " + name);
        if (value.is_string() && value.get_ref<const string &>().empty())
            throw std::invalid_argument("Empty request field " + name);
    }
}

Json dispatch(std::unique_ptr<vulhost::Session> &current, const Json &request) {
    const auto op = request.at("op").get<string>();
    Json response{{"ok", true}};
    if (op == "load") {
        fields(request, {"ir", "main", "top", "project", "components", "libraries", "assets"});
        vulhost::Input input;
        input.ir = request.value("ir", "");
        input.main = request.value("main", "");
        input.top = request.value("top", "");
        input.project = request.value("project", "");
        input.components = request.value("components", std::vector<string>{});
        input.libraries = request.value("libraries", std::vector<string>{});
        input.assets = request.value("assets", std::map<string, string>{});
        current = std::make_unique<vulhost::Session>(input);
        return response;
    }
    if (!current) throw std::runtime_error("Load a project first");
    const auto out = request.at("out").get<string>();
    if (op == "export") {
        fields(request, {"backend", "out"});
        response["snapshot"] = current->exportSnapshot(request.at("backend").get<string>(), out);
    } else if (op == "simgen") {
        fields(request, {"out"});
        current->generate("sim", out);
    } else if (op == "rtlgen") {
        fields(request, {"out", "circt"});
        current->generate(request.value("circt", false) ? "circt" : "rtl", out);
    } else throw std::invalid_argument("Unknown operation " + op);
    return response;
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 1) {
        std::cout << "Usage: vulserver\nRead JSON Lines on stdin, one load, simgen, rtlgen or export per line.\n";
        return argc == 2 && (string(argv[1]) == "--help" || string(argv[1]) == "-h") ? 0 : 2;
    }
    // Reserve the response stream for JSON even when a backend or child logs to stdout.
    auto *responses = ::fdopen(::fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3), "w");
    if (!responses || ::dup2(STDERR_FILENO, STDOUT_FILENO) < 0) return 1;
    std::unique_ptr<vulhost::Session> current;
    string line;
    while (std::getline(std::cin, line)) {
        Json response;
        try {
            response = dispatch(current, parse(line));
        } catch (const std::exception &error) {
            response = {{"ok", false}, {"error", error.what()}};
        }
        auto bytes = response.dump(-1, ' ', false, Json::error_handler_t::replace);
        if (std::fprintf(responses, "%s\n", bytes.c_str()) < 0 || std::fflush(responses)) return 1;
    }
    return std::fclose(responses) || std::cin.bad() ? 1 : 0;
}
