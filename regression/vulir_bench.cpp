// Also compiles against the unmodified baseline model. One size per process.
#include "vulir/operations.hpp"
#include <sys/resource.h>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>

namespace {
using namespace vulir;
void require(bool ok) {
    if (!ok) throw std::runtime_error("editor benchmark operation failed");
}
template<class Action> int64_t median(Action action) {
    using namespace std::chrono;
    vector<int64_t> samples;
    action(0);
    for (int i=1;i<=21;++i) {
        auto start=steady_clock::now();
        action(i);
        samples.push_back(duration_cast<nanoseconds>(steady_clock::now()-start).count());
    }
    std::ranges::sort(samples);
    return samples[10];
}
}

int main(int argc,char **argv) {
    if (argc!=2) return 2;
    int count=std::stoi(argv[1]);
    if (count<10) return 2;
    Project p;
    Unit u{"module","m","Top"};
    for (int i=0;i<count;++i) {
        auto id="r"+std::to_string(i);
        u.decls.push_back({"register",id,{{"name",id},{"type","bool"}}});
    }
    auto last=u.decls.back().id;
    require(p.execute(AddUnit{std::move(u)}).ok());
    p.clearHistory();
    auto read=median([&](int) { require(p.execute(GetNode{last}).get<Node>().id==last); });
    auto refs=median([&](int) { require(p.execute(FindReferences{last}).get<References>().complete); });
    auto edit=median([&](int i) {
        require(p.execute(SetAttribute{last,"type",i%2 ? "bool":"Int<8>"}).ok());
        p.clearHistory();
    });
    auto batch=median([&](int i) {
        vector<SetAttribute> changes;
        vector<const VulOperation *> commands;
        changes.reserve(10);
        for (int k=count-10;k<count;++k)
            commands.push_back(&changes.emplace_back("r"+std::to_string(k),"type",i%2 ? "bool":"Int<8>"));
        require(p.applyBatch(p.revision(),commands).ok());
        p.clearHistory();
    });
    rusage usage{};
    require(getrusage(RUSAGE_SELF,&usage)==0);
    std::cout << "nodes=" << count << " samples=21 read_ns=" << read << " refs_ns=" << refs
              << " edit_ns=" << edit << " batch10_ns=" << batch << " peak_KiB=" << usage.ru_maxrss << '\n';
}
