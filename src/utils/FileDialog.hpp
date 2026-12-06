#pragma once

#include <Geode/utils/file.hpp>
#include <functional>
#include <filesystem>

namespace pt {

    using FilePickCallback =
        std::function<void(geode::Result<std::optional<std::filesystem::path>>)>;

    geode::utils::file::FilePickOptions::Filter imageFilter();
    geode::utils::file::FilePickOptions::Filter audioFilter();
    geode::utils::file::FilePickOptions::Filter videoFilter();
    geode::utils::file::FilePickOptions::Filter mediaFilter();
    // images, gifs, videos, webp and vector svgs for the editor object importer.
    geode::utils::file::FilePickOptions::Filter editorMediaFilter();
    geode::utils::file::FilePickOptions::Filter pngFilter();
    geode::utils::file::FilePickOptions::Filter gifFilter();
    // images + windows cursors (.cur/.ico/.ani) + .zip packs.
    geode::utils::file::FilePickOptions::Filter cursorAssetFilter();
    // geometry dash level exports for the official slots.
    geode::utils::file::FilePickOptions::Filter gmdFilter();
    // texture studio shared packs.
    geode::utils::file::FilePickOptions::Filter jsonFilter();
    // Paimon Mods semantic block packages (.pmod).
    geode::utils::file::FilePickOptions::Filter pmodFilter();
    geode::utils::file::FilePickOptions::Filter paiFilter();

    // fire-and-forget pickers.
    void pickImage(FilePickCallback callback);
    void pickCursorAsset(FilePickCallback callback);
    void pickGif(FilePickCallback callback);
    void pickGmd(FilePickCallback callback);
    void pickJson(FilePickCallback callback);
    void pickPmod(FilePickCallback callback);
    void pickPai(FilePickCallback callback);
    void pickAudio(FilePickCallback callback);
    void pickVideo(FilePickCallback callback);
    void pickMedia(FilePickCallback callback);
    void pickEditorMedia(FilePickCallback callback);
    void saveImage(std::string const& defaultName, FilePickCallback callback);
    void saveJson(std::string const& defaultName, FilePickCallback callback);
    void savePmod(std::string const& defaultName, FilePickCallback callback);
    void savePai(std::string const& defaultName, FilePickCallback callback);
    void pickFolder(FilePickCallback callback);
    void pickFolder(std::filesystem::path const& defaultPath, FilePickCallback callback);
    void cancelPendingFilePick();

}
