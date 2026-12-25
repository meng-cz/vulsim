// Exercise all drivers on the very same in-memory edit, without re-reading
// a renamed source file or modifying the journal's endpoint names.
#include "vulcpp/project_parser.hpp"
#include "vulir/project.hpp"
#include <fstream>
#include <iostream>

namespace {
using namespace vulir;
namespace fs = std::filesystem;
void write(const GeneratedFiles &files,const fs::path &root) {
    if (!files.ok()) throw std::runtime_error(files.status.message);
    for (auto &[name,bytes] : files.files) {
        auto path = root / name;
        fs::create_directories(path.parent_path());
        std::ofstream file;
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.open(path,std::ios::binary);
        file.write(bytes.data(),bytes.size());
        file.close();
        if (files.executables.contains(name)) fs::permissions(path,fs::perms::owner_exec,fs::perm_options::add);
    }
}

void generate(const fs::path &root,const string &file,const string &oldName,const string &newName,bool circt) {
    auto p = vulcpp::readProject({}, {}, file);
    auto rows = p.execute(FindByName{"",oldName}).get<Rows>();
    if (rows.items.size()!=1) throw std::runtime_error("expected one instance");
    auto id = std::get<string>(rows.items.front().at("id"));
    BuildOptions options;
    options.journal=true;
    options.test_driver=true;
    write(p.simgen(options),root/"before");
    auto plan=p.planRename(id,newName);
    auto result=p.commit(plan,Coverage::LoadedStructureOnly);
    if (!result.ok()) throw std::runtime_error(result.status.message);
    if (p.execute(GetNode{id}).get<Node>().attrs.at("name")!=newName)
        throw std::runtime_error("rename was not applied");
    write(p.simgen(options),root/"sim");
    write(p.rtlgen(options),root/"rtl");
    if (circt) {
        options.circt=true;
        write(p.rtlgen(options),root/"circt");
    }
    if (p.revision()!=result.revision) throw std::runtime_error("generation edited project");
}
} // namespace
int main(int argc,char **argv) try {
    if (argc!=3) return 2;
    const bool circt=string(argv[2])=="1";
    generate(fs::path(argv[1])/"prodcon","example/prodcon/Main.utb","cons","sink",circt);
    generate(fs::path(argv[1])/"array","regression/array/Rename.utb","mesh","grid",circt);
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
