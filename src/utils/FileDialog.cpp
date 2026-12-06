#include "FileDialog.hpp"
#include "FilesystemPath.hpp"

#include <Geode/utils/file.hpp>
#include <Geode/utils/general.hpp>
#include <Geode/utils/async.hpp>

using namespace geode::prelude;
namespace gfile = geode::utils::file;

// holder keeps the pending pick alive; one dialog at a time.
using FilePickHolder =
    geode::async::TaskHolder<Result<std::optional<asp::fs::Path>>>;

// leaked on purpose: async runtime outlives teardown.
static FilePickHolder& s_filePickHolder = *new FilePickHolder();

namespace pt {
namespace {

auto stdPickCallback(FilePickCallback callback) {
    return [callback = std::move(callback)](Result<std::optional<asp::fs::Path>> result) {
        if (result.isErr()) {
            callback(Err(std::move(result).unwrapErr()));
            return;
        }
        auto selected = std::move(result).unwrap();
        if (!selected) {
            callback(Ok(std::optional<std::filesystem::path>{}));
            return;
        }
        callback(Ok(std::optional<std::filesystem::path>{paimon::paths::toStdPath(*selected)}));
    };
}

} // namespace

gfile::FilePickOptions::Filter imageFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "Image Files (*.png, *.jpg, *.jpeg, *.webp, *.gif, *.bmp, *.tiff, *.tga, *.psd, *.qoi, *.jxl)";
    f.files = {"*.png", "*.jpg", "*.jpeg", "*.webp", "*.gif", "*.bmp", "*.tiff", "*.tif", "*.tga", "*.psd", "*.qoi", "*.jxl"};
    return f;
}

gfile::FilePickOptions::Filter audioFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "Audio Files (*.mp3, *.ogg, *.opus, *.wav, *.flac, *.m4a)";
    f.files = {"*.mp3", "*.ogg", "*.opus", "*.oga", "*.wav", "*.flac", "*.m4a"};
    return f;
}

gfile::FilePickOptions::Filter videoFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "Video Files (*.mp4, *.mov, *.m4v)";
    f.files = {"*.mp4", "*.mov", "*.m4v"};
    return f;
}

gfile::FilePickOptions::Filter mediaFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "Images & Videos (*.png, *.jpg, *.gif, *.webp, *.mp4, *.mov, *.avi ...)";
    f.files = {
        "*.png", "*.jpg", "*.jpeg", "*.webp", "*.gif", "*.bmp", "*.tiff", "*.tif",
        "*.tga", "*.psd", "*.qoi", "*.jxl",
        "*.mp4", "*.mov", "*.m4v", "*.mpg", "*.mpeg", "*.avi", "*.wmv", "*.mkv", "*.webm"
    };
    return f;
}

gfile::FilePickOptions::Filter editorMediaFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "Images, SVG, WebP, GIF & Videos (*.svg, *.webp, *.png, *.jpg, *.gif, *.mp4 ...)";
    f.files = {
        "*.svg", "*.webp", "*.png", "*.jpg", "*.jpeg", "*.gif", "*.bmp", "*.tiff", "*.tif",
        "*.tga", "*.psd", "*.qoi", "*.jxl",
        "*.mp4", "*.mov", "*.m4v", "*.mpg", "*.mpeg", "*.avi", "*.wmv", "*.mkv", "*.webm"
    };
    return f;
}

gfile::FilePickOptions::Filter pngFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "PNG Image (*.png)";
    f.files = {"*.png"};
    return f;
}

gfile::FilePickOptions::Filter gifFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "GIF Animation (*.gif)";
    f.files = {"*.gif"};
    return f;
}

gfile::FilePickOptions::Filter cursorAssetFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "Cursors & Packs (*.png, *.gif, *.cur, *.ani, *.ico, *.zip ...)";
    f.files = {
        "*.png", "*.jpg", "*.jpeg", "*.webp", "*.gif", "*.bmp", "*.tiff", "*.tif",
        "*.tga", "*.psd", "*.qoi", "*.jxl",
        "*.cur", "*.ani", "*.ico",
        "*.zip"
    };
    return f;
}

gfile::FilePickOptions::Filter gmdFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "Geometry Dash Levels (*.gmd)";
    f.files = {"*.gmd"};
    return f;
}

gfile::FilePickOptions::Filter jsonFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "Texture Studio Pack (*.json)";
    f.files = {"*.json"};
    return f;
}

gfile::FilePickOptions::Filter pmodFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "Paimon Mod (*.pmod, *.json)";
    f.files = {"*.pmod", "*.json"};
    return f;
}

gfile::FilePickOptions::Filter paiFilter() {
    gfile::FilePickOptions::Filter f;
    f.description = "PaiLang (*.pai, *.txt)";
    f.files = {"*.pai", "*.txt"};
    return f;
}

void pickPai(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {paiFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void savePai(std::string const& defaultName, FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::SaveFile, {asp::fs::Path(defaultName), {paiFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickImage(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {imageFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickCursorAsset(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {cursorAssetFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickGif(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {gifFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickGmd(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {gmdFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickJson(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {jsonFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickPmod(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {pmodFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickAudio(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {audioFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickVideo(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {videoFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickMedia(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {mediaFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickEditorMedia(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFile, {std::nullopt, {editorMediaFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void saveImage(std::string const& defaultName, FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::SaveFile, {asp::fs::Path(defaultName), {pngFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void saveJson(std::string const& defaultName, FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::SaveFile, {asp::fs::Path(defaultName), {jsonFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void savePmod(std::string const& defaultName, FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::SaveFile, {asp::fs::Path(defaultName), {pmodFilter()}}),
        stdPickCallback(std::move(cb))
    );
}

void pickFolder(FilePickCallback cb) {
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFolder, {}),
        stdPickCallback(std::move(cb))
    );
}

void pickFolder(std::filesystem::path const& defaultPath, FilePickCallback cb) {
    std::optional<asp::fs::Path> defPath;
    if (!defaultPath.empty()) {
        std::error_code ec;
        if (std::filesystem::is_directory(defaultPath, ec)) {
            defPath = paimon::paths::toSdkPath(defaultPath);
        }
    }
    s_filePickHolder.spawn("Paimbnails FilePicker",
        gfile::pick(gfile::PickMode::OpenFolder, {defPath, {}}),
        stdPickCallback(std::move(cb))
    );
}

void cancelPendingFilePick() {
    s_filePickHolder.cancel();
}

} // namespace pt
