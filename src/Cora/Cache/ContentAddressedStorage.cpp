#include <Cora/Support/ContentAddressedStorage.h>
#include <Cora/Support/SHA256.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <fstream>
#include <utility>

namespace cora::cache
{
    namespace
    {
        std::atomic<std::uint64_t> nextTemporaryId{0};

        bool isSafeLabelCharacter(unsigned char character) noexcept
        {
            return std::isalnum(character) != 0 || character == '-' || character == '_' || character == '.';
        }

        std::string safeExtension(std::string_view extension)
        {
            std::string result;
            result.reserve(extension.size());
            for (const unsigned char character : extension)
            {
                result.push_back(isSafeLabelCharacter(character)
                                     ? static_cast<char>(character)
                                     : '_');
            }
            return result;
        }

        cora::core::Digest digestOf(const std::vector<std::uint8_t> &bytes)
        {
            return cora::crypto::SHA256::hash(bytes.data(), bytes.size());
        }
    } // namespace

    ContentAddressedStorage::ContentAddressedStorage(std::filesystem::path root,
                                                     CachePolicy policy)
        : root_(std::move(root)), policy_(policy)
    {}

    std::string ContentAddressedStorage::namespaceName(CacheNamespace name)
    {
        switch (name)
        {
        case CacheNamespace::Manifest: return "h";
        case CacheNamespace::Object: return "o";
        case CacheNamespace::CIR: return "c";
        case CacheNamespace::Temporary: return "t";
        }
        return "t";
    }

    std::string ContentAddressedStorage::safeLabel(std::string_view label)
    {
        std::string result;
        result.reserve(label.size());
        for (const unsigned char character : label)
            result.push_back(isSafeLabelCharacter(character) ? static_cast<char>(character) : '_');
        return result.empty() ? "artifact" : result;
    }

    std::filesystem::path ContentAddressedStorage::pathFor(CacheNamespace name,
                                                            const cora::core::Digest &key,
                                                            std::string_view label,
                                                            std::string_view extension) const
    {
        return root_ / namespaceName(name) / key.hex() /
               (safeLabel(label) + safeExtension(extension));
    }

    std::filesystem::path ContentAddressedStorage::manifestPath(
        const cora::core::Digest &key, std::string_view label) const
    {
        return pathFor(CacheNamespace::Manifest, key, label, ".manifest");
    }

    CacheLookup ContentAddressedStorage::lookup(CacheNamespace name,
                                                const cora::core::Digest &key,
                                                std::string_view label,
                                                std::string_view extension) const
    {
        CacheLookup result;
        result.key = key;
        result.path = pathFor(name, key, label, extension);
        if (policy_ == CachePolicy::Disabled)
        {
            result.reason = "cache disabled";
            return result;
        }

        std::error_code error;
        if (!std::filesystem::is_regular_file(result.path, error))
        {
            result.reason = error && error != std::errc::no_such_file_or_directory
                                ? "cache lookup error: " + error.message()
                                : "cache miss";
            return result;
        }
        if (name != CacheNamespace::Manifest)
        {
            const auto manifest = manifestPath(key, label);
            if (!std::filesystem::is_regular_file(manifest, error))
            {
                result.reason = "cache miss: missing manifest";
                return result;
            }
            const auto bytes = read(result.path, &result.reason);
            if (!bytes)
                return result;
            result.contentDigest = digestOf(*bytes);
            const auto manifestBytes = read(manifest, &result.reason);
            if (!manifestBytes)
                return result;
            const std::string manifestText(manifestBytes->begin(), manifestBytes->end());
            const std::string expected =
                "key=" + key.hex() + "\ncontent=" +
                result.contentDigest.hex() + "\nlabel=" +
                safeLabel(label) + "\n";
            if (manifestText != expected)
            {
                result.reason = "cache miss: invalid artifact manifest";
                return result;
            }
        }
        result.hit = true;
        result.reason = "cache hit";
        return result;
    }

    std::optional<std::vector<std::uint8_t>> ContentAddressedStorage::read(
        const std::filesystem::path &path,
        std::string *error) const
    {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input)
        {
            if (error)
                *error = "unable to open cache artifact " + path.string();
            return std::nullopt;
        }

        const std::streampos end = input.tellg();
        if (end < 0)
        {
            if (error)
                *error = "unable to size cache artifact " + path.string();
            return std::nullopt;
        }
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(end));
        input.seekg(0);
        if (!bytes.empty())
            input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (input.gcount() != static_cast<std::streamsize>(bytes.size()))
        {
            if (error)
                *error = "unable to read cache artifact " + path.string();
            return std::nullopt;
        }
        return bytes;
    }

    std::filesystem::path ContentAddressedStorage::temporaryPath() const
    {
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto id = nextTemporaryId.fetch_add(1, std::memory_order_relaxed);
        return root_ / "t" / ("artifact-" + std::to_string(now) + "-" + std::to_string(id) + ".partial");
    }

    CacheWrite ContentAddressedStorage::publishFile(const std::filesystem::path &destination,
                                                    const std::filesystem::path &source)
    {
        CacheWrite result;
        result.path = destination;

        if (policy_ != CachePolicy::Enabled)
        {
            result.error = policy_ == CachePolicy::ReadOnly ? "cache is read-only" : "cache is disabled";
            return result;
        }

        std::error_code error;
        std::filesystem::create_directories(destination.parent_path(), error);
        if (error)
        {
            result.error = "unable to create cache directory: " + error.message();
            return result;
        }

        if (std::filesystem::exists(destination, error))
        {
            result.published = !error;
            if (error)
                result.error = "unable to inspect existing cache artifact: " + error.message();
            else
                std::filesystem::remove(source, error);
            if (error)
            {
                result.published = false;
                result.error = "unable to remove redundant cache temporary file: " +
                               error.message();
            }
            return result;
        }

        std::filesystem::rename(source, destination, error);
        if (error)
        {
            // Another worker may have won the race between exists() and
            // rename().  The destination remains the authoritative artifact.
            std::error_code existsError;
            if (std::filesystem::exists(destination, existsError))
            {
                std::error_code removeError;
                std::filesystem::remove(source, removeError);
                if (removeError)
                {
                    result.error =
                        "unable to remove redundant cache temporary file: " +
                        removeError.message();
                    return result;
                }
                result.published = true;
                return result;
            }
            result.error = "unable to publish cache artifact: " + error.message();
            std::filesystem::remove(source);
            return result;
        }

        result.published = true;
        return result;
    }

    CacheWrite ContentAddressedStorage::put(CacheNamespace name,
                                            const cora::core::Digest &key,
                                            std::string_view label,
                                            std::string_view extension,
                                            const std::vector<std::uint8_t> &bytes)
    {
        CacheWrite result;
        result.path = pathFor(name, key, label, extension);
        if (policy_ != CachePolicy::Enabled)
        {
            result.error = policy_ == CachePolicy::ReadOnly ? "cache is read-only" : "cache is disabled";
            return result;
        }

        std::error_code error;
        bool artifactExists = std::filesystem::is_regular_file(result.path, error);
        if (error && error != std::errc::no_such_file_or_directory)
        {
            result.error = "unable to inspect cache artifact: " + error.message();
            return result;
        }
        error.clear();

        const cora::core::Digest contentDigest = digestOf(bytes);
        if (artifactExists)
        {
            std::string readError;
            const auto existing = read(result.path, &readError);
            if (!existing)
            {
                result.error = readError;
                return result;
            }
            if (digestOf(*existing) != contentDigest)
            {
                if (name != CacheNamespace::Manifest)
                {
                    std::string manifestError;
                    const auto existingManifest =
                        read(manifestPath(key, label), &manifestError);
                    const std::string expectedExistingManifest =
                        "key=" + key.hex() + "\ncontent=" +
                        digestOf(*existing).hex() + "\nlabel=" +
                        safeLabel(label) + "\n";
                    const bool existingIsVerified =
                        existingManifest &&
                        std::string(existingManifest->begin(),
                                    existingManifest->end()) ==
                            expectedExistingManifest;
                    if (existingIsVerified)
                    {
                        result.error =
                            "cache key collision: existing artifact has different content";
                        return result;
                    }
                }
                std::filesystem::remove(result.path, error);
                if (error)
                {
                    result.error = "unable to replace invalid cache artifact: " +
                                   error.message();
                    return result;
                }
                artifactExists = false;
            }
        }

        if (!artifactExists)
        {
            const std::filesystem::path temporary = temporaryPath();
            std::filesystem::create_directories(temporary.parent_path(), error);
            if (error)
            {
                result.error = "unable to create cache temporary directory: " +
                               error.message();
                return result;
            }
            {
                std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
                if (!output)
                {
                    result.error = "unable to create cache temporary file";
                    return result;
                }
                if (!bytes.empty())
                    output.write(reinterpret_cast<const char *>(bytes.data()),
                                 static_cast<std::streamsize>(bytes.size()));
                output.flush();
                if (!output)
                {
                    result.error = "unable to write cache temporary file";
                    output.close();
                    std::filesystem::remove(temporary, error);
                    return result;
                }
            }

            result = publishFile(result.path, temporary);
            if (!result.published)
                return result;
            std::string readError;
            const auto published = read(result.path, &readError);
            if (!published || digestOf(*published) != contentDigest)
            {
                result.published = false;
                result.error =
                    published
                        ? "cache key collision: concurrent artifact has different content"
                        : readError;
                return result;
            }
        }

        result.published = true;
        result.path = pathFor(name, key, label, extension);
        if (name != CacheNamespace::Manifest)
        {
            const auto manifestWrite =
                publishManifest(key, label, contentDigest);
            if (!manifestWrite.published)
            {
                result.published = false;
                result.error = "unable to publish cache manifest: " +
                               manifestWrite.error;
            }
        }
        return result;
    }

    CacheWrite ContentAddressedStorage::publishManifest(
        const cora::core::Digest &key, std::string_view label,
        const cora::core::Digest &contentDigest)
    {
        const std::string manifest =
            "key=" + key.hex() + "\ncontent=" + contentDigest.hex() +
            "\nlabel=" + safeLabel(label) + "\n";
        const std::vector<std::uint8_t> manifestBytes(manifest.begin(),
                                                      manifest.end());
        return put(CacheNamespace::Manifest, key, label, ".manifest",
                   manifestBytes);
    }

    CacheWrite ContentAddressedStorage::putFile(CacheNamespace name,
                                                const cora::core::Digest &key,
                                                std::string_view label,
                                                std::string_view extension,
                                                const std::filesystem::path &source)
    {
        CacheWrite result;
        result.path = pathFor(name, key, label, extension);
        if (policy_ != CachePolicy::Enabled)
        {
            result.error = policy_ == CachePolicy::ReadOnly ? "cache is read-only" : "cache is disabled";
            return result;
        }

        std::string readError;
        const auto bytes = read(source, &readError);
        if (!bytes)
        {
            result.error = readError;
            return result;
        }
        return put(name, key, label, extension, *bytes);
    }

    std::vector<std::filesystem::path> ContentAddressedStorage::list(CacheNamespace name) const
    {
        std::vector<std::filesystem::path> result;
        const std::filesystem::path directory = root_ / namespaceName(name);
        std::error_code error;
        if (!std::filesystem::is_directory(directory, error))
            return result;

        for (const auto &keyDirectory : std::filesystem::directory_iterator(directory, error))
        {
            if (error)
                break;
            if (!keyDirectory.is_directory())
                continue;
            for (const auto &artifact : std::filesystem::directory_iterator(keyDirectory.path(), error))
            {
                if (error)
                    break;
                if (artifact.is_regular_file())
                    result.push_back(artifact.path());
            }
        }
        return result;
    }

    bool ContentAddressedStorage::clean(CacheNamespace name, std::string *error)
    {
        if (policy_ == CachePolicy::ReadOnly || policy_ == CachePolicy::Disabled)
        {
            if (error)
                *error = "cache policy does not permit cleanup";
            return false;
        }

        std::error_code filesystemError;
        std::filesystem::remove_all(root_ / namespaceName(name), filesystemError);
        if (filesystemError)
        {
            if (error)
                *error = "unable to clean cache: " + filesystemError.message();
            return false;
        }
        return true;
    }

} // namespace cora::cache
