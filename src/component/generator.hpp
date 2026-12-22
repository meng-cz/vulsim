#pragma once

#include "package.hpp"
#include <json/json.hpp>
#include <mutex>

namespace vulcomponent {
using Json = nlohmann::json;
struct Metadata { Json value; };

std::int64_t providerValue(const std::string &expression, const BuildTarget &, const Json &request);
const Implementation &selectProvider(const Package &package, const BuildTarget &target,
    const Json &request, const std::string &instance, Json *explain = nullptr);

// Build-scoped. Consumers parse and check candidates before committing them
// to persistent storage. Dropping this object abandons unverified entries.
class Generators {
    struct Task;
    std::mutex mutex_;
    std::map<std::string, std::shared_ptr<Task>> tasks_;
    std::shared_ptr<Task> run(const Package &, const Implementation *, const Json &, const BuildTarget &);
public:
    GeneratorOptions options;
    size_t describe_calls = 0, generate_calls = 0, cache_hits = 0;
    std::filesystem::path describe(const Package &, const Json &request, Extractions &sources);
    std::shared_ptr<const Package> generate(const Package &, const Implementation &,
                                           const Json &request, const BuildTarget &);
    void publish();
};
} // namespace vulcomponent
