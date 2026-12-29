#include "internal.hpp"
#include "codec.hpp"
#include <openssl/evp.h>
#include <cstdlib>
#include <fstream>

namespace vulir {
namespace fs = std::filesystem;
using statics::Json;
using statics::Blobs;

std::shared_ptr<const fs::path> statics::temporaryDirectory(const fs::path &base) {
    auto pattern = (fs::absolute(base) / "vulstatic-XXXXXX").string();
    if (!mkdtemp(pattern.data()))
        raiseDiagnostic(failure(ErrorCode::IR_IO,"Cannot create temporary directory in " + base.string()));
    return {new fs::path(pattern), [](const fs::path *path) {
        std::error_code error;
        fs::remove_all(*path,error);
        delete path;
    }};
}

string statics::digest(std::string_view bytes) {
    unsigned char hash[EVP_MAX_MD_SIZE];
    unsigned size;
    if (EVP_Digest(bytes.data(),bytes.size(),hash,&size,EVP_sha256(),nullptr) != 1)
        raiseDiagnostic(failure(ErrorCode::IR_IO,"Cannot compute SHA-256 digest"));
    constexpr char hex[] = "0123456789abcdef";
    string result;
    result.reserve(2 * size);
    for (unsigned i = 0; i < size; ++i) {
        result += hex[hash[i] >> 4];
        result += hex[hash[i] & 15];
    }
    return result;
}

namespace {
void check(bool condition, const string &pointer, string reason, ErrorCode code = ErrorCode::IR_SCHEMA) {
    if (!condition) raiseDiagnostic(failure(code,std::move(reason),pointer));
}

const string &text(const Json &record, const string &key, const string &path) {
    auto it = record.find(key);
    check(it != record.end() && it->is_string(),path + "/" + key,"Expected string");
    const auto &value = it->get_ref<const string &>();
    check(value.find('\0') == string::npos,path + "/" + key,"Unexpected NUL");
    return value;
}

string readFile(const fs::path &path, const string &pointer) {
    check(fs::is_regular_file(fs::symlink_status(path)),pointer,
          "Missing or invalid file " + path.string(), ErrorCode::IR_NOT_FOUND);
    std::ifstream stream(path, std::ios::binary);
    string bytes(fs::file_size(path), '\0');
    check(bool(stream.read(bytes.data(),bytes.size())) && stream.peek() == std::ifstream::traits_type::eof(),
          pointer,"Failed to read " + path.string(),ErrorCode::IR_IO);
    return bytes;
}

void writeFile(const fs::path &path, const string &bytes) {
    std::ofstream stream;
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream.open(path,std::ios::binary);
    stream << bytes;
    stream.close();
}

bool logicalUri(const string &uri) {
    if (uri.empty() || uri.find('\\') != string::npos) return false;
    auto colon = uri.find(':');
    size_t start = 0;
    if (colon != string::npos) {
        auto scheme = uri.substr(0,colon);
        for (auto &c : scheme) if (c >= 'A' && c <= 'Z') c += 'a'-'A';
        if (scheme.size() < 2 || scheme == "file" || scheme.front() < 'a' || scheme.front() > 'z' ||
            scheme.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789+.-") != string::npos)
            return false;
        start = colon + (uri.compare(colon,3,"://") == 0 ? 3 : 1);
    }
    const fs::path path = uri.substr(start);
    if (path.empty() || path.is_absolute()) return false;
    for (const auto &part : path) if (part == ".." || part == ".") return false;
    return true;
}

void validateDebug(const Json &debug, const Json &manifest) {
    check(debug.is_object() && debug.size() == 2 && debug.contains("locations") &&
          debug.at("locations").is_array(),"/locations","Expected debug.json locations");
    check(text(debug,"snapshotId","") == text(manifest,"snapshotId",""),"/snapshotId",
          "Mismatched debug.json ID",ErrorCode::IR_ID);
    size_t i = 0;
    for (const auto &location : debug.at("locations")) {
        const string path = "/locations/" + std::to_string(i++);
        const bool segment = location.contains("segment");
        check(location.is_object() && location.size() == (segment ? 5 : 4),path,"Invalid debug.json location");
        check(logicalUri(text(location,"uri",path)),path + "/uri","Expected logical URI");
        auto number = [&](const string &key) {
            auto it = location.find(key);
            check(it != location.end() && it->is_number_unsigned() && it->get<uint64_t>() <= UINT32_MAX,
                  path + "/" + key,"Expected uint32");
            return it->get<uint32_t>();
        };
        check(number("line") > 0,path + "/line","Expected positive line");
        number("column");
        const auto &pointer = text(location,"pointer",path);
        try {
            const auto &record = manifest.at(Json::json_pointer(pointer));
            check(record.is_object(),path + "/pointer","Expected manifest record");
            if (segment) {
                auto n = number("segment");
                check(record.contains("code") && record.contains("ends") && n < record.at("ends").size(),
                      path + "/segment","Invalid code segment");
            }
        } catch (const Json::exception &) {
            raiseDiagnostic(failure(ErrorCode::IR_ID,"Invalid debug.json reference " + pointer,path + "/pointer"));
        }
    }
}

void checkBlobs(Blobs &blobs, const fs::path &dir, const Json &manifest) {
    if (!dir.empty())
        check(fs::is_directory(fs::symlink_status(dir)),"/files","Missing blobs directory",ErrorCode::IR_IO);
    check(manifest.contains("files") && manifest.at("files").is_array(),"/files","Expected file table");
    std::set<string> used;
    size_t i = 0;
    for (const auto &file : manifest.at("files")) {
        const string path = "/files/" + std::to_string(i++);
        const auto &hash = text(file,"digest",path);
        check(hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == string::npos,
              path + "/digest","Expected SHA-256 digest");
        if (used.insert(hash).second) {
            if (!dir.empty()) blobs.emplace(hash,readFile(dir/hash,path + "/digest"));
            check(blobs.contains(hash),path + "/digest","Missing blob " + hash,ErrorCode::IR_NOT_FOUND);
            check(statics::digest(blobs.at(hash)) == hash,path + "/digest",
                  "Damaged blob " + hash,ErrorCode::IR_IO);
        }
        check(text(file,"size",path) == std::to_string(blobs.at(hash).size()),path + "/size",
              "Incorrect blob size for " + hash,ErrorCode::IR_IO);
    }
    check(used.size() == blobs.size(),"/files","Unexpected unreferenced blob",ErrorCode::IR_IO);
    if (dir.empty()) return;
    for (const auto &entry : fs::directory_iterator(dir))
        check(blobs.contains(entry.path().filename().string()),"/files",
              "Unexpected blob " + entry.path().string(),ErrorCode::IR_IO);
}

fs::path directory(fs::path path) {
    check(!path.empty(),{},"Missing directory",ErrorCode::IR_IO);
    path = fs::absolute(path);
    // Strip trailing separators before symlink_status, which would otherwise
    // dereference a directory symlink named with a trailing slash.
    while (path.has_relative_path() && (!path.has_filename() || path.filename() == "."))
        path = path.parent_path();
    return path;
}

void verifyIdentity(Json &manifest) {
    statics::checkStaticShape(manifest);
    const string id = text(manifest,"snapshotId","");
    manifest.erase("snapshotId");
    check(statics::digest(manifest.dump()) == id,"/snapshotId","Manifest digest mismatch",ErrorCode::IR_ID);
    manifest["snapshotId"] = id;
}
} // namespace

const string &StaticSnapshot::id() const { return project().records().at("snapshotId").get_ref<const string &>(); }
const vulcomponent::BuildTarget &StaticSnapshot::target() const { return data_->target; }
const StaticProject &StaticSnapshot::project() const { return data_->project; }

const Blobs &StaticSnapshot::blobs() const { return data_->blobs; }

StaticSnapshot loadStatic(const fs::path &source) try {
    const auto root = directory(source);
    check(fs::is_directory(fs::symlink_status(root)),{},"Expected directory " + root.string(),ErrorCode::IR_IO);
    std::optional<string> debug;
    for (const auto &entry : fs::directory_iterator(root)) {
        const auto name = entry.path().filename();
        if (name == "debug.json") debug = readFile(entry.path(),{});
        else check(name == "static.json" || name == "blobs",{},
                   "Unexpected snapshot entry " + name.string(),ErrorCode::IR_IO);
    }
    return statics::SnapshotBuilder::checked(readFile(root/"static.json",{}),std::move(debug),{},root/"blobs");
} catch (const fs::filesystem_error &error) {
    raiseDiagnostic(failure(ErrorCode::IR_IO,error.what()));
}

StaticSnapshot statics::SnapshotBuilder::candidate(Json manifest, Blobs blobs) {
    manifest["snapshotId"] = digest(manifest.dump());
    return checked(manifest.dump(),{},std::move(blobs),{});
}

StaticSnapshot statics::SnapshotBuilder::checked(string raw, std::optional<string> debug, Blobs blobs,
                                                const fs::path &blobDirectory) try {
    auto model = parseStrictJson(raw);
    verifyIdentity(model);
    checkBlobs(blobs,blobDirectory,model);
    if (debug) validateDebug(parseStrictJson(*debug),model);

    // Never rewrite raw: another valid encoding of the same Code changes the ID.
    auto project = statics::decodeProject(std::move(model));
    statics::validateDefinitions(project.records());
    statics::validateTree(project.records());
    statics::validateInputs(project.records(),blobs);
    return StaticSnapshot(std::make_shared<StaticSnapshot::Data>(
        std::move(raw),std::move(debug),std::move(blobs),std::move(project)));
} catch (const Json::exception &error) {
    raiseDiagnostic(failure(ErrorCode::IR_SCHEMA,error.what()));
}

static void writePackage(const fs::path &root, const string &raw, const Blobs &blobs,
                           const std::optional<string> &debug) {
    fs::create_directories(root/"blobs");
    for (const auto &[hash,bytes] : blobs) writeFile(root/"blobs"/hash,bytes);
    writeFile(root/"static.json",raw);
    if (debug) writeFile(root/"debug.json",*debug);
}

fs::path statics::outputDirectory(const fs::path &destination) {
    const auto dest = directory(destination);
    const auto status = fs::symlink_status(dest);
    check(!fs::exists(status) || (fs::is_directory(status) && fs::is_empty(dest)),{},
          "Expected new or empty directory " + dest.string(),ErrorCode::IR_IO);
    // A new output under an existing package would invalidate its closed file set.
    for (auto dir = fs::weakly_canonical(dest.parent_path()); dir.has_relative_path(); dir = dir.parent_path())
        check(!fs::is_regular_file(dir/"static.json") || !fs::is_directory(dir/"blobs"),{},
              "Output inside a static snapshot: " + dest.string(),ErrorCode::IR_IO);
    return dest;
}

void saveStatic(const StaticSnapshot &snapshot, const fs::path &destination) try {
    const auto dest = statics::outputDirectory(destination);
    fs::create_directories(dest.parent_path());
    const auto stage = statics::temporaryDirectory(dest.parent_path());
    const auto &data = *snapshot.data_;
    writePackage(*stage/"snapshot",data.serialized,data.blobs,data.debug);
    fs::rename(*stage/"snapshot",dest);
} catch (const std::exception &error) {
    raiseDiagnostic(diagnose({},error,ErrorCode::IR_IO));
}
} // namespace vulir
