#include <Cora/Driver/Manifest.h>

#include <mytoml/mytoml.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace cora::driver
{
    namespace
    {
        [[nodiscard]] std::optional<std::string> stringValue(
            const mytoml::toml &table, const char *key)
        {
            if (!table.contains(key))
                return std::nullopt;
            const mytoml::toml &value = table.at(key);
            if (!value.is_string())
                return std::nullopt;
            return value.as_string();
        }

        [[nodiscard]] const mytoml::toml *projectSection(
            const mytoml::toml &document)
        {
            if (document.contains("project"))
                return &document.at("project");
            if (document.contains("package"))
                return &document.at("package");
            return nullptr;
        }
    } // namespace

    std::optional<Manifest> loadManifest(const std::filesystem::path &file,
                                         std::string &error)
    {
        std::ifstream input(file, std::ios::binary);
        if (!input)
        {
            error = "cannot open manifest: " + file.string();
            return std::nullopt;
        }

        try
        {
            const mytoml::toml document = mytoml::toml::parse(input);
            Manifest manifest;
            manifest.path = file;
            manifest.root = file.parent_path();
            if (manifest.root.empty())
                manifest.root = ".";

            if (const mytoml::toml *project = projectSection(document))
            {
                if (const auto name = stringValue(*project, "name"))
                    manifest.name = *name;
                if (const auto version = stringValue(*project, "version"))
                    manifest.version = *version;
                if (const auto edition = stringValue(*project, "edition"))
                    manifest.edition = *edition;
                if (const auto entry = stringValue(*project, "root"))
                    manifest.entry = manifest.root / *entry;
                if (const auto entry = stringValue(*project, "entry"))
                    manifest.entry = manifest.root / *entry;
            }

            if (document.contains("build"))
            {
                const mytoml::toml &build = document.at("build");
                if (const auto entry = stringValue(build, "root"))
                    manifest.entry = manifest.root / *entry;
            }

            if (manifest.entry.empty())
            {
                const std::filesystem::path conventional =
                    manifest.root / "src" / "main.cora";
                std::error_code code;
                if (std::filesystem::is_regular_file(conventional, code))
                    manifest.entry = conventional;
            }

            return manifest;
        }
        catch (const std::exception &exception)
        {
            error = "invalid manifest '" + file.string() + "': " +
                    exception.what();
            return std::nullopt;
        }
    }

    std::optional<Manifest> findManifest(const std::filesystem::path &start,
                                         std::string &error)
    {
        std::error_code code;
        std::filesystem::path directory = start;
        if (!std::filesystem::is_directory(directory, code))
            directory = directory.parent_path();
        directory = std::filesystem::absolute(directory, code);
        if (code)
            directory = start;

        for (;;)
        {
            const std::filesystem::path candidate = directory / "cora.toml";
            if (std::filesystem::is_regular_file(candidate, code))
                return loadManifest(candidate, error);
            const std::filesystem::path parent = directory.parent_path();
            if (parent.empty() || parent == directory)
                break;
            directory = parent;
        }

        error = "no cora.toml found";
        return std::nullopt;
    }

} // namespace cora::driver
