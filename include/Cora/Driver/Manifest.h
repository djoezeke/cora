#ifndef CORA_DRIVER_MANIFEST_H
#define CORA_DRIVER_MANIFEST_H

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace cora::driver
{
    struct ProjectTarget
    {
        std::string name;
        std::string backend;
        std::string path;
    };

    struct Manifest
    {
        std::filesystem::path path;
        std::filesystem::path root;
        std::filesystem::path entry;
        std::string name;
        std::string version;
        std::string edition;
        std::vector<ProjectTarget> targets;
    };

    /// Locate `cora.toml` at or above `start` and parse it with mytoml.
    [[nodiscard]] std::optional<Manifest> findManifest(
        const std::filesystem::path &start, std::string &error);

    /// Parse a specific manifest file.
    [[nodiscard]] std::optional<Manifest> loadManifest(
        const std::filesystem::path &file, std::string &error);

} // namespace cora::driver

#endif // CORA_DRIVER_MANIFEST_H
