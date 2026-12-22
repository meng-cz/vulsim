#pragma once

#include "component/generator.hpp"
#include <regex>
#include "type.h"
#include "stringop.hpp"
#include "argparse.hpp"
#include <fstream>
#include "errormsg.hpp"

inline void componentOptions(argparse::ArgumentParser &parser, bool standalone = false) {
    parser.add_argument("-c","--component").append().help("import a .vul, manifest directory or .vulcomp");
    parser.add_argument("-C","--component-lib").append().help("search a component library (first match wins)");
    parser.add_argument("--trust").append().help("authorize generators by local directory or package digest");
    parser.add_argument("--cache").default_value(std::string{}).help("generator cache directory");
    parser.add_argument("--report").default_value(std::string{}).help("write component build statistics and bindings as JSON");
    parser.add_argument("--timeout").scan<'i',int>().default_value(30).help("generator timeout in seconds");
    parser.add_argument("--vendor").default_value(std::string("generic")).help("implementation vendor");
    parser.add_argument("--family").default_value(std::string("generic")).help("device family");
    parser.add_argument("--header").append().help("additional project .uh file, in dependency order");
    parser.add_argument("--param").append().help("NAME=compile-time expression");
    parser.add_argument("--type").append().help("NAME=type expression");
    parser.add_argument("--option").append().help("NAME=option value");
    if (!standalone) {
        parser.add_argument("--test-component").default_value(std::string{}).help("require this package and apply bindings to its instances");
        parser.add_argument("--instance").default_value(std::string{}).help("restrict --test-component to a concrete path, e.g. top.lanes[1].queue");
        parser.add_argument("--report-only").flag().help("stop after elaboration and write the binding report");
        parser.add_argument("--test-release").flag().help("use release implementations with a runnable test driver");
    }
}

inline vulcomponent::Imports componentImports(const argparse::ArgumentParser &p, bool standalone = false) {
    vulcomponent::Imports i(p.get<std::vector<std::string>>("--component"),
                            p.get<std::vector<std::string>>("--component-lib"));
    i.target.vendor = p.get<std::string>("--vendor");
    i.target.family = p.get<std::string>("--family");
    i.options.trust = p.get<std::vector<std::string>>("--trust");
    i.options.cache = p.get<std::string>("--cache");
    i.options.timeout = p.get<int>("--timeout");
    if (i.options.timeout < 1) throw VulException("E_ARG: --timeout must be positive");
    i.report = p.get<std::string>("--report");
    i.headers = p.get<std::vector<std::string>>("--header");
    for (auto [flag, kind] : {std::pair{"--param", VulArgumentExpression::Value},
                              std::pair{"--type", VulArgumentExpression::Type},
                              std::pair{"--option", VulArgumentExpression::Option}}) {
        for (const auto &assignment : p.get<std::vector<std::string>>(flag)) {
            const auto split = assignment.find('=');
            auto name = stringop::trim(assignment.substr(0,split));
            auto value = split == std::string::npos ? std::string{} : stringop::trim(assignment.substr(split + 1));
            if (!isValidIdentifier(name) || value.empty())
                throw VulException(std::string("E_ARG: expected NAME=VALUE for ") + flag + ", got " + assignment);
            if (!i.bindings.emplace(name,VulArgumentExpression{kind,value}).second)
                throw VulException("E_ARG: duplicate binding " + name);
        }
    }
    if (!standalone) {
        i.test_component = p.get<std::string>("--test-component");
        i.test_instance = p.get<std::string>("--instance");
        if (p.is_used("--instance") && stringop::trim(i.test_instance).empty())
            throw VulException("E_ARG: --instance requires a nonempty instance path");
        if (!i.test_instance.empty() && i.test_component.empty())
            throw VulException("E_ARG: --instance requires --test-component");
        i.target.release = p.get<bool>("--test-release");
        if (i.test_component.empty() && (!i.bindings.empty() || i.target.release))
            throw VulException("E_ARG: --test-component is required for test bindings and --test-release");
        if (!i.test_component.empty() && !i.candidates.contains(i.test_component))
            throw VulException("E_BIND: test component was not imported: " + i.test_component);
    }
    return i;
}

inline void writeComponentReport(const vulcomponent::Imports &imports, const std::string &json) {
    if (imports.report.empty()) return;
    if (imports.report.has_parent_path()) std::filesystem::create_directories(imports.report.parent_path());
    std::ofstream out(imports.report);
    if (!(out << json << '\n')) throw VulException("Cannot write " + imports.report.string());
}

// A failed elaboration or backend must invalidate an earlier successful report,
// including failures that occur after the project has already been frozen.
inline int runComponentGenerator(int argc, char **argv, int (*generate)(int,char **)) {
    std::string message;
    try {
        const int status = generate(argc,argv);
        if (status == 0) return 0;
        message = "generator returned " + std::to_string(status);
    } catch (const std::exception &error) {
        message = error.what();
        std::cerr << "ERROR: " << message << std::endl;
    } catch (...) {
        message = "Unknown internal error";
        std::cerr << "ERROR: " << message << std::endl;
    }
    vulcomponent::Imports request;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--report" && i+1 < argc) request.report = argv[++i];
        if (arg.starts_with("--report=")) request.report = arg.substr(9);
    }
    if (!request.report.empty()) {
        try {
            std::regex pattern(R"(\bE_[A-Z_]+\b)");
            std::string code = "E_GENERATE";
            for (std::sregex_iterator it(message.begin(),message.end(),pattern),end; it != end; ++it)
                code = it->str();
            vulcomponent::Json failure = {{"status","FAIL"},{"error",{{"code",code},{"message",message}}}};
            writeComponentReport(request,failure.dump());
        } catch (const std::exception &error) {
            std::cerr << "ERROR: " << error.what() << std::endl;
        }
    }
    return 1;
}
