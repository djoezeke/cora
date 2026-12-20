/**
 * @file cache.test.cpp
 * @brief Regression tests for manifest encoding, CIR persistence invariants,
 *        content-addressed cache integrity/promotion, and the hash hint cache.
 */

#include <Cora/CIR/CIR.h>
#include <Cora/CIR/Reader.h>
#include <Cora/CIR/Writer.h>
#include <Cora/Cache/CasStore.h>
#include <Cora/Cache/Hash.h>
#include <Cora/Cache/HashCache.h>
#include <Cora/Cache/Manifest.h>
#include <Cora/Cache/ManifestFormat.h>
#include <Cora/Support/Fsync.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace cache = cora::cache;
namespace cir = cora::cir;
namespace fs = std::filesystem;

constexpr std::size_t kCirHeaderSize = 52;

/**
 * @brief Temporary directory deleted automatically after a test.
 */
struct TempDir {
    fs::path path;

    TempDir() {
        static std::atomic<std::uint64_t> counter{0};
        const auto stamp =
            std::chrono::steady_clock::now().time_since_epoch().count();
        const std::uint64_t seq =
            counter.fetch_add(1, std::memory_order_relaxed);
        path = fs::temp_directory_path() /
               ("cora_cache_test_" + std::to_string(stamp) + "_" +
                std::to_string(seq));
        std::error_code ec;
        fs::create_directories(path, ec);
    }

    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

[[nodiscard]] std::vector<std::uint8_t> bytesOf(std::string_view text) {
    std::vector<std::uint8_t> out(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        out[index] = static_cast<std::uint8_t>(text[index]);
    }
    return out;
}

void writeText(const fs::path& path, std::string_view text) {
    const std::vector<std::uint8_t> data = bytesOf(text);
    cora::support::write_file_durable(path, data);
}

[[nodiscard]] cache::Hash hashText(std::string_view text) {
    return cache::hash_bytes(text);
}

[[nodiscard]] cache::Hash hashBytes(
    const std::vector<std::uint8_t>& data) {
    return cache::hash_bytes(std::span<const std::uint8_t>(data));
}

[[nodiscard]] bool existsFile(const fs::path& path) {
    std::error_code ec;
    return fs::exists(path, ec) && fs::is_regular_file(path, ec);
}

[[nodiscard]] std::size_t countFiles(const fs::path& directory) {
    std::error_code ec;
    std::size_t count = 0;
    if (!fs::exists(directory, ec)) {
        return 0;
    }
    for (const fs::directory_entry& entry :
         fs::directory_iterator(directory, ec)) {
        if (entry.is_regular_file(ec)) {
            ++count;
        }
    }
    return count;
}

void appendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(
            static_cast<std::uint8_t>((value >> shift) & 0xFFU));
    }
}

void appendString(std::vector<std::uint8_t>& out, std::string_view text) {
    appendU32(out, static_cast<std::uint32_t>(text.size()));
    out.insert(out.end(), text.begin(), text.end());
}

[[nodiscard]] cache::Manifest makeManifest(const cache::Hash& key,
                                           const cache::Hash& cir_hash,
                                           const cache::Hash& iface_hash) {
    cache::Manifest manifest;
    manifest.key = key;
    manifest.source_paths = {"src/a.cora", "src/b.cora"};
    manifest.source_hashes = {hashText("source-a"), hashText("source-b")};
    manifest.iface_hash = iface_hash;
    manifest.impl_hash = hashText("impl");
    manifest.cir_hash = cir_hash;
    manifest.syntactic_config_hash = hashText("config");
    manifest.frontend_version_hash = hashText("frontend");
    manifest.target = "x86_64-pc-windows-msvc";
    manifest.deps = {{"dep", hashText("dep")}};
    manifest.created_unix = 1'700'000'000ULL;
    return manifest;
}

[[nodiscard]] cir::Module sampleModule() {
    cir::Module module;
    module.line_starts = {0};
    module.imports.push_back(cir::Import{"dep"});
    cir::Decl decl;
    decl.name = "alpha";
    decl.owner = "Owner";
    decl.kind = cir::DeclKind::Function;
    decl.is_export = true;
    decl.chunk_index = 0;
    module.decls.push_back(std::move(decl));

    cir::Chunk chunk;
    (void)chunk.emit(cir::Op::Function, 0, 0, 0);
    (void)chunk.strings.intern("alpha");
    (void)chunk.emit(cir::Op::Ret, 0, 0, 1);
    module.chunks.push_back(std::move(chunk));
    return module;
}

struct CirLayout {
    std::size_t decl_records_offset = 0;
    std::size_t chunk_count_offset = 0;
};

[[nodiscard]] CirLayout layoutOf(const cir::Module& module) {
    std::size_t offset = kCirHeaderSize;
    offset += 4 + 4 * module.line_starts.size();
    offset += 4;
    for (const cir::Import& import : module.imports) {
        offset += 4 + import.name.size();
    }
    offset += 4;  // declaration count
    CirLayout layout;
    layout.decl_records_offset = offset;
    offset += module.decls.size() * 88;
    offset += 4;  // name pool length
    for (const cir::Decl& decl : module.decls) {
        offset += decl.name.size() + decl.owner.size();
    }
    layout.chunk_count_offset = offset;
    return layout;
}

[[nodiscard]] std::vector<std::byte> serialized(const cir::Module& module) {
    std::vector<std::byte> image;
    cir::Writer::write(module, image);
    return image;
}

void writeU32LE(std::vector<std::byte>& bytes, std::size_t offset,
                std::uint32_t value) {
    for (int index = 0; index < 4; ++index) {
        bytes.at(offset + static_cast<std::size_t>(index)) =
            static_cast<std::byte>((value >> (index * 8)) & 0xFFU);
    }
}

void resealCirImage(std::vector<std::byte>& image) {
    const std::span<const std::uint8_t> payload(
        reinterpret_cast<const std::uint8_t*>(image.data() +
                                              kCirHeaderSize),
        image.size() - kCirHeaderSize);
    const cache::Hash digest = cache::hash_bytes(payload);
    std::memcpy(image.data() + 20, digest.bytes.data(), digest.size());
}

[[nodiscard]] cir::Module readImage(const std::vector<std::byte>& image) {
    cir::Module loaded;
    cir::Reader::read(loaded, image);
    return loaded;
}

}  // namespace

TEST_CASE("Manifest format round-trips and bounds malformed input",
          "[cache][manifest]") {
    const cache::Manifest manifest =
        makeManifest(hashText("key"), hashText("cir"), hashText("iface"));
    const std::vector<std::uint8_t> bytes =
        cache::serialize_manifest(manifest);
    REQUIRE(cache::serialize_manifest(manifest) == bytes);

    const std::optional<cache::Manifest> decoded =
        cache::deserialize_manifest(bytes);
    REQUIRE(decoded.has_value());
    REQUIRE(*decoded == manifest);

    cache::Manifest future = manifest;
    future.format_version = "cora-manifest-v99";
    REQUIRE_FALSE(
        cache::deserialize_manifest(cache::serialize_manifest(future))
            .has_value());

    cache::Manifest mismatched = manifest;
    mismatched.source_hashes.pop_back();
    REQUIRE_THROWS_AS(cache::serialize_manifest(mismatched),
                      std::invalid_argument);

    for (std::size_t length = 0; length < bytes.size(); ++length) {
        REQUIRE_FALSE(cache::deserialize_manifest(
                          std::span<const std::uint8_t>(bytes.data(), length))
                          .has_value());
    }

    std::vector<std::uint8_t> corrupted = bytes;
    corrupted.at(0) = static_cast<std::uint8_t>(corrupted.at(0) ^ 0x5AU);
    REQUIRE_FALSE(cache::deserialize_manifest(corrupted).has_value());

    std::vector<std::uint8_t> trailing = bytes;
    trailing.push_back(0);
    REQUIRE_FALSE(cache::deserialize_manifest(trailing).has_value());

    // A huge declared path vector must be rejected before allocating.
    std::vector<std::uint8_t> oversized = {'C', 'R', 'M', '1'};
    appendString(oversized, "cora-manifest-v1");
    appendString(oversized, "cir");
    oversized.insert(oversized.end(), cache::Hash::SIZE, 0);
    appendU32(oversized, 9'000'000U);
    REQUIRE_FALSE(cache::deserialize_manifest(oversized).has_value());

    // Mismatched path/hash counts are rejected.
    std::vector<std::uint8_t> mismatch = {'C', 'R', 'M', '1'};
    appendString(mismatch, "cora-manifest-v1");
    appendString(mismatch, "cir");
    mismatch.insert(mismatch.end(), cache::Hash::SIZE, 0);
    appendU32(mismatch, 0U);
    appendU32(mismatch, 1U);
    REQUIRE_FALSE(cache::deserialize_manifest(mismatch).has_value());

    // A huge dependency count is rejected using the remaining byte budget.
    std::vector<std::uint8_t> huge_deps = {'C', 'R', 'M', '1'};
    appendString(huge_deps, "cora-manifest-v1");
    appendString(huge_deps, "cir");
    huge_deps.insert(huge_deps.end(), cache::Hash::SIZE, 0);  // key
    appendU32(huge_deps, 0U);                                 // paths
    appendU32(huge_deps, 0U);                                 // hashes
    huge_deps.insert(huge_deps.end(), 5U * cache::Hash::SIZE, 0);
    appendString(huge_deps, "target");
    appendU32(huge_deps, 9'000'000U);
    REQUIRE_FALSE(cache::deserialize_manifest(huge_deps).has_value());
}

TEST_CASE("StringPool enforces offset and length invariants",
          "[cir][stringpool]") {
    cir::StringPool pool;
    REQUIRE(pool.intern("") == cir::NO_STRING);
    const cir::StringRef alpha = pool.intern("alpha");
    const cir::StringRef beta = pool.intern("beta");
    REQUIRE(pool.intern("alpha") == alpha);
    REQUIRE(alpha == 0U);
    REQUIRE(beta == 5U);
    REQUIRE(pool.at(alpha) == "alpha");
    REQUIRE(pool.at(beta) == "beta");
    REQUIRE(pool.contains(alpha, 5U));
    REQUIRE_FALSE(pool.contains(alpha, 4U));
    REQUIRE(pool.inBounds(alpha, 5U));
    REQUIRE(pool.inBounds(alpha, 9U));
    REQUIRE_FALSE(pool.inBounds(alpha, 10U));
    REQUIRE(pool.inBounds(beta, 4U));
    REQUIRE_FALSE(pool.inBounds(beta, 5U));
    REQUIRE(pool.inBounds(9U, 0U));
    REQUIRE_FALSE(pool.inBounds(10U, 0U));
    REQUIRE(pool.inBounds(cir::NO_STRING, 0U));
    REQUIRE_FALSE(pool.inBounds(cir::NO_STRING, 1U));
    REQUIRE(pool.at(cir::NO_STRING).empty());
    REQUIRE(pool.contains(cir::NO_STRING, 0U));
    REQUIRE(pool.inBounds(cir::NO_STRING, 0U));

    const std::vector<std::uint8_t> one_byte = {'a'};
    REQUIRE_THROWS_AS(
        pool.loadFrom(one_byte, std::vector<std::uint32_t>{0U}),
        std::runtime_error);
    REQUIRE_THROWS_AS(
        pool.loadFrom(one_byte, std::vector<std::uint32_t>{2U}),
        std::runtime_error);
    REQUIRE_THROWS_AS(
        pool.loadFrom(one_byte, std::vector<std::uint32_t>{1U, 1U}),
        std::runtime_error);
    REQUIRE_THROWS_AS(
        pool.loadFrom(std::vector<std::uint8_t>{},
                      std::vector<std::uint32_t>{0U}),
        std::runtime_error);

    const std::vector<std::uint8_t> valid = {'a', 'b', 'c'};
    const std::vector<std::uint32_t> lengths = {1U, 2U};
    pool.loadFrom(valid, lengths);
    REQUIRE(pool.size() == 2U);
    REQUIRE(pool.at(0U) == "a");
    REQUIRE(pool.at(1U) == "bc");
    REQUIRE(pool.at(2U).empty());
    REQUIRE(pool.intern("a") == 0U);
    REQUIRE(pool.intern("bc") == 1U);
    const cir::StringRef appended = pool.intern("de");
    REQUIRE(appended == 3U);
    REQUIRE(pool.at(appended) == "de");
}

TEST_CASE("CIR Writer and Reader reject malformed images",
          "[cir][serialize]") {
    const cir::Module module = sampleModule();
    const std::vector<std::byte> original = serialized(module);
    const cir::Module loaded = readImage(original);
    REQUIRE(loaded.decls.size() == 1U);
    REQUIRE(loaded.decls[0].name == "alpha");
    REQUIRE(loaded.decls[0].owner == "Owner");
    REQUIRE(loaded.decls[0].is_export);
    REQUIRE(loaded.chunks.size() == 1U);
    REQUIRE(loaded.chunks[0].strings.at(0U) == "alpha");

    const CirLayout layout = layoutOf(module);

    std::vector<std::byte> bad_export = original;
    bad_export.at(layout.decl_records_offset + 9) = std::byte{2};
    resealCirImage(bad_export);
    REQUIRE_THROWS_AS(readImage(bad_export), std::runtime_error);

    std::vector<std::byte> bad_chunk = original;
    writeU32LE(bad_chunk, layout.decl_records_offset + 76, 1U);
    resealCirImage(bad_chunk);
    REQUIRE_THROWS_AS(readImage(bad_chunk), std::runtime_error);

    std::vector<std::byte> bad_name = original;
    writeU32LE(bad_name, layout.decl_records_offset + 4, 1'000U);
    resealCirImage(bad_name);
    REQUIRE_THROWS_AS(readImage(bad_name), std::runtime_error);

    cir::Module no_body = sampleModule();
    no_body.decls[0].chunk_index = cir::NO_DECL;
    const cir::Module no_body_loaded = readImage(serialized(no_body));
    REQUIRE(no_body_loaded.decls[0].chunk_index == cir::NO_DECL);

    std::vector<std::byte> buffer;
    cir::Module bad_op = sampleModule();
    bad_op.chunks[0].op[0] = static_cast<cir::Op>(255);
    REQUIRE_THROWS_AS(cir::Writer::write(bad_op, buffer),
                      std::invalid_argument);

    cir::Module bad_columns = sampleModule();
    bad_columns.chunks[0].data.pop_back();
    REQUIRE_THROWS_AS(cir::Writer::write(bad_columns, buffer),
                      std::length_error);

    cir::Module bad_index = sampleModule();
    bad_index.decls[0].chunk_index = 5U;
    REQUIRE_THROWS_AS(cir::Writer::write(bad_index, buffer),
                      std::invalid_argument);

    cir::Module bad_kind = sampleModule();
    bad_kind.decls[0].kind = static_cast<cir::DeclKind>(99);
    REQUIRE_THROWS_AS(cir::Writer::write(bad_kind, buffer),
                      std::invalid_argument);
}

TEST_CASE("CasStore verifies blob digests and quarantines corruption",
          "[cache][cas]") {
    TempDir root;
    const fs::path local = root.path / "local";
    const fs::path global = root.path / "global";
    cache::CasStoreOptions opts;
    opts.mode = cache::CasStoreOptions::Mode::LocalOnly;
    cache::CasStore store(local, global, opts);

    const std::vector<std::uint8_t> data = bytesOf("cir payload bytes");
    const cache::Hash hash = hashBytes(data);
    store.store_blob(hash, data, cache::BlobKind::Cir);
    store.store_blob(hash, data, cache::BlobKind::Cir);

    const fs::path blob_path = local / "c" / (hash.to_hex() + ".cir");
    REQUIRE(existsFile(blob_path));
    REQUIRE(store.has_blob(hash, cache::BlobKind::Cir));
    const std::optional<std::vector<std::uint8_t>> got =
        store.load_blob(hash, cache::BlobKind::Cir);
    REQUIRE(got.has_value());
    REQUIRE(*got == data);

    const cache::Hash wrong_hash = hashText("different digest");
    REQUIRE_THROWS_AS(store.store_blob(wrong_hash, data, cache::BlobKind::Cir),
                      cora::support::CacheError);
    REQUIRE_FALSE(store.has_blob(wrong_hash, cache::BlobKind::Cir));

    // Existing differing content is quarantined and the write fails.
    writeText(blob_path, "corrupt local entry");
    REQUIRE_THROWS_AS(store.store_blob(hash, data, cache::BlobKind::Cir),
                      cora::support::CacheError);
    REQUIRE_FALSE(existsFile(blob_path));
    REQUIRE_FALSE(store.load_blob(hash, cache::BlobKind::Cir).has_value());
    REQUIRE(countFiles(local / "trash") >= 1U);

    // Reading a corrupted entry never returns its bytes.
    store.store_blob(hash, data, cache::BlobKind::Cir);
    REQUIRE(store.has_blob(hash, cache::BlobKind::Cir));
    writeText(blob_path, "tampered!");
    REQUIRE_FALSE(store.load_blob(hash, cache::BlobKind::Cir).has_value());
    REQUIRE_FALSE(existsFile(blob_path));
    REQUIRE_FALSE(store.has_blob(hash, cache::BlobKind::Cir));
}

TEST_CASE("CasStore validates manifest keys and existing entries",
          "[cache][cas]") {
    TempDir root;
    const fs::path local = root.path / "local";
    const fs::path global = root.path / "global";
    cache::CasStoreOptions opts;
    opts.mode = cache::CasStoreOptions::Mode::LocalOnly;
    cache::CasStore store(local, global, opts);

    const cache::Hash key = hashText("manifest-key");
    const cache::Manifest manifest =
        makeManifest(key, hashText("cir"), hashText("iface"));
    store.store_manifest(manifest);

    const fs::path manifest_path =
        local / "m" / (key.to_hex() + ".bin");
    REQUIRE(existsFile(manifest_path));
    const std::optional<cache::Manifest> loaded =
        store.load_manifest(key);
    REQUIRE(loaded.has_value());
    REQUIRE(*loaded == manifest);

    // A manifest stored under a different key is rejected and quarantined.
    const cache::Hash other_key = hashText("other-key");
    const fs::path other_path =
        local / "m" / (other_key.to_hex() + ".bin");
    cora::support::write_file_durable(
        other_path, cache::serialize_manifest(manifest));
    REQUIRE_FALSE(store.load_manifest(other_key).has_value());
    REQUIRE_FALSE(existsFile(other_path));

    // Existing differing manifest content is quarantined and fails the put.
    cache::Manifest modified = manifest;
    modified.target = "different-target";
    cora::support::write_file_durable(
        manifest_path, cache::serialize_manifest(modified));
    REQUIRE_THROWS_AS(store.store_manifest(manifest),
                      cora::support::CacheError);
    REQUIRE_FALSE(existsFile(manifest_path));
    REQUIRE_FALSE(store.load_manifest(key).has_value());

    // Malformed manifest bytes are also quarantined.
    store.store_manifest(manifest);
    writeText(manifest_path, "not a manifest");
    REQUIRE_FALSE(store.load_manifest(key).has_value());
    REQUIRE_FALSE(existsFile(manifest_path));
    REQUIRE(countFiles(local / "trash") >= 3U);
}

TEST_CASE("CasStore promotion validates digests and blob ordering",
          "[cache][cas][promotion]") {
    TempDir root;
    const fs::path local = root.path / "local";
    const fs::path global = root.path / "global";

    cache::CasStoreOptions global_opts;
    global_opts.mode = cache::CasStoreOptions::Mode::GlobalOnly;
    cache::CasStore global_store(fs::path{}, global, global_opts);

    cache::CasStoreOptions shared_opts;
    shared_opts.mode = cache::CasStoreOptions::Mode::Shared;
    cache::CasStore shared(local, global, shared_opts);

    // Valid global blob is promoted on load.
    const std::vector<std::uint8_t> blob_data = bytesOf("shared blob");
    const cache::Hash blob_hash = hashBytes(blob_data);
    global_store.store_blob(blob_hash, blob_data, cache::BlobKind::Cir);
    const fs::path local_blob =
        local / "c" / (blob_hash.to_hex() + ".cir");
    REQUIRE_FALSE(existsFile(local_blob));
    REQUIRE(shared.load_blob(blob_hash, cache::BlobKind::Cir) ==
            std::optional<std::vector<std::uint8_t>>{blob_data});
    REQUIRE(existsFile(local_blob));

    // Corrupt global blob is quarantined and never promoted or returned.
    const std::vector<std::uint8_t> bad_data = bytesOf("integrity check");
    const cache::Hash bad_hash = hashBytes(bad_data);
    global_store.store_blob(bad_hash, bad_data, cache::BlobKind::Cir);
    const fs::path global_bad =
        global / "c" / (bad_hash.to_hex() + ".cir");
    writeText(global_bad, "tampered global");
    REQUIRE_FALSE(shared.load_blob(bad_hash, cache::BlobKind::Cir).has_value());
    REQUIRE_FALSE(existsFile(local / "c" / (bad_hash.to_hex() + ".cir")));
    REQUIRE_FALSE(existsFile(global_bad));

    // Manifest promotion publishes referenced blobs before the manifest.
    const std::vector<std::uint8_t> cir_data = bytesOf("manifest cir");
    const std::vector<std::uint8_t> iface_data = bytesOf("manifest iface");
    const cache::Hash cir_hash = hashBytes(cir_data);
    const cache::Hash iface_hash = hashBytes(iface_data);
    const cache::Hash key = hashText("promoted-manifest-key");
    const cache::Manifest manifest =
        makeManifest(key, cir_hash, iface_hash);
    global_store.store_blob(cir_hash, cir_data, cache::BlobKind::Cir);
    global_store.store_blob(iface_hash, iface_data, cache::BlobKind::Iface);
    global_store.store_manifest(manifest);

    const std::optional<cache::Manifest> promoted =
        shared.load_manifest(key);
    REQUIRE(promoted.has_value());
    REQUIRE(*promoted == manifest);
    REQUIRE(existsFile(local / "c" / (cir_hash.to_hex() + ".cir")));
    REQUIRE(existsFile(local / "c" / (iface_hash.to_hex() + ".iface")));
    REQUIRE(existsFile(local / "m" / (key.to_hex() + ".bin")));
    REQUIRE(shared.load_blob(cir_hash, cache::BlobKind::Cir) ==
            std::optional<std::vector<std::uint8_t>>{cir_data});
    REQUIRE(shared.load_blob(iface_hash, cache::BlobKind::Iface) ==
            std::optional<std::vector<std::uint8_t>>{iface_data});

    // A corrupt referenced blob blocks local manifest publication.
    const std::vector<std::uint8_t> good_cir = bytesOf("good cir");
    const std::vector<std::uint8_t> good_iface = bytesOf("good iface");
    const cache::Hash good_cir_hash = hashBytes(good_cir);
    const cache::Hash good_iface_hash = hashBytes(good_iface);
    global_store.store_blob(good_cir_hash, good_cir, cache::BlobKind::Cir);
    global_store.store_blob(good_iface_hash, good_iface,
                            cache::BlobKind::Iface);
    const fs::path corrupt_iface =
        global / "c" / (good_iface_hash.to_hex() + ".iface");
    writeText(corrupt_iface, "bad iface");
    const cache::Hash partial_key = hashText("partial-promotion-key");
    const cache::Manifest partial =
        makeManifest(partial_key, good_cir_hash, good_iface_hash);
    global_store.store_manifest(partial);
    REQUIRE(shared.load_manifest(partial_key).has_value());
    REQUIRE_FALSE(existsFile(local / "m" / (partial_key.to_hex() + ".bin")));
    REQUIRE_FALSE(
        existsFile(local / "c" / (good_iface_hash.to_hex() + ".iface")));
    REQUIRE_FALSE(existsFile(corrupt_iface));
}

TEST_CASE("CasStore respects promotion policy and WriteThrough mode",
          "[cache][cas][promotion]") {
    TempDir root;
    const fs::path local = root.path / "local";
    const fs::path global = root.path / "global";

    cache::CasStoreOptions global_opts;
    global_opts.mode = cache::CasStoreOptions::Mode::GlobalOnly;
    cache::CasStore global_store(fs::path{}, global, global_opts);

    const std::vector<std::uint8_t> cir_data = bytesOf("cir write");
    const std::vector<std::uint8_t> iface_data = bytesOf("iface write");
    const cache::Hash cir_hash = hashBytes(cir_data);
    const cache::Hash iface_hash = hashBytes(iface_data);
    const cache::Hash key = hashText("policy-key");
    const cache::Manifest manifest =
        makeManifest(key, cir_hash, iface_hash);
    global_store.store_blob(cir_hash, cir_data, cache::BlobKind::Cir);
    global_store.store_blob(iface_hash, iface_data, cache::BlobKind::Iface);
    global_store.store_manifest(manifest);

    cache::CasStoreOptions no_promote_opts;
    no_promote_opts.mode = cache::CasStoreOptions::Mode::Shared;
    no_promote_opts.promote_on_hit = false;
    cache::CasStore no_promote(local, global, no_promote_opts);
    REQUIRE(no_promote.load_blob(cir_hash, cache::BlobKind::Cir) ==
            std::optional<std::vector<std::uint8_t>>{cir_data});
    REQUIRE(no_promote.load_manifest(key) ==
            std::optional<cache::Manifest>{manifest});
    REQUIRE_FALSE(existsFile(local / "c" / (cir_hash.to_hex() + ".cir")));
    REQUIRE_FALSE(existsFile(local / "m" / (key.to_hex() + ".bin")));

    const fs::path wt_local = root.path / "wt_local";
    const fs::path wt_global = root.path / "wt_global";
    cache::CasStoreOptions wt_opts;
    wt_opts.mode = cache::CasStoreOptions::Mode::WriteThrough;
    cache::CasStore write_through(wt_local, wt_global, wt_opts);
    write_through.store_blob(cir_hash, cir_data, cache::BlobKind::Cir);
    write_through.store_manifest(manifest);
    REQUIRE(existsFile(wt_local / "c" / (cir_hash.to_hex() + ".cir")));
    REQUIRE(existsFile(wt_global / "c" / (cir_hash.to_hex() + ".cir")));
    REQUIRE(existsFile(wt_local / "m" / (key.to_hex() + ".bin")));
    REQUIRE(existsFile(wt_global / "m" / (key.to_hex() + ".bin")));
}

TEST_CASE("HashCache hashes files and safely refreshes hints",
          "[cache][hashcache]") {
    TempDir root;
    const fs::path cache_root = root.path / "cache";
    const fs::path source = root.path / "input.cora";
    cache::HashCache hash_cache(cache_root);

    writeText(source, "alpha");
    const cache::Hash alpha_hash = hashText("alpha");
    REQUIRE(hash_cache.content_hash(source) == alpha_hash);
    const fs::path hint_path = hash_cache.hint_path_for(source);
    REQUIRE(hint_path.extension() == ".hint");
    REQUIRE(hint_path.parent_path().filename() == "h");
    REQUIRE(existsFile(hint_path));

    hash_cache.clear_memory_cache();
    REQUIRE(hash_cache.content_hash(source) == alpha_hash);

    writeText(source, "beta longer");
    const cache::Hash beta_hash = hashText("beta longer");
    REQUIRE(hash_cache.content_hash(source) == beta_hash);

    // Corrupt hints of the wrong size are ignored and replaced.
    writeText(hint_path, "corrupt hint");
    hash_cache.clear_memory_cache();
    writeText(source, "gamma even longer");
    const cache::Hash gamma_hash = hashText("gamma even longer");
    REQUIRE(hash_cache.content_hash(source) == gamma_hash);
    REQUIRE(fs::file_size(hint_path) == 68U);

    // Corrupt hints with the exact expected size are also ignored.
    writeText(hint_path, std::string(68, '\0'));
    hash_cache.clear_memory_cache();
    writeText(source, "delta 0123456789");
    const cache::Hash delta_hash = hashText("delta 0123456789");
    REQUIRE(hash_cache.content_hash(source) == delta_hash);
    REQUIRE(hash_cache.try_content_hash(source) == delta_hash);
    REQUIRE_FALSE(
        hash_cache.try_content_hash(root.path / "missing.cora").has_value());
}

TEST_CASE("HashCache is safe under concurrent hint updates",
          "[cache][hashcache]") {
    TempDir root;
    const fs::path cache_root = root.path / "cache";
    const fs::path source = root.path / "shared.cora";
    writeText(source, "concurrent content");
    const cache::Hash expected = hashText("concurrent content");
    cache::HashCache hash_cache(cache_root);

    constexpr std::size_t thread_count = 4;
    std::vector<cache::Hash> results(thread_count);
    std::vector<std::thread> threads;
    threads.reserve(thread_count);
    for (std::size_t index = 0; index < thread_count; ++index) {
        threads.emplace_back([&, index] {
            results[index] = hash_cache.content_hash(source);
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    for (const cache::Hash& result : results) {
        REQUIRE(result == expected);
    }
}
