#include "../../../utils/FilesystemPath.hpp"
#include "OpenVectorBootstrap.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../../utils/stb_image.h"
#include "../../menu-music/services/ToolBinaryFetch.hpp"

#include <Geode/loader/Loader.hpp>
#include <Geode/loader/Log.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/utils/string.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fmt/format.h>
#include <limits>
#include <memory>
#include <new>

using namespace geode::prelude;

namespace paimon::gifimport {

using paimon::loc::tx;

namespace {

constexpr std::size_t kMaxTarUncompressedBytes = 128ull * 1024 * 1024;
constexpr std::size_t kMaxSingleBinaryBytes = 32ull * 1024 * 1024;

bool skipGzipHeader(std::uint8_t const* data, std::size_t size, std::size_t& offsetOut) {
    if (!data || size < 18) return false;
    if (data[0] != 0x1F || data[1] != 0x8B || data[2] != 0x08) return false;
    std::uint8_t const flg = data[3];
    std::size_t pos = 10;
    if (flg & 0x04) { // FEXTRA
        if (pos + 2 > size) return false;
        std::uint16_t xlen = static_cast<std::uint16_t>(data[pos] | (data[pos + 1] << 8));
        pos += 2 + xlen;
        if (pos > size) return false;
    }
    if (flg & 0x08) { // FNAME
        while (pos < size && data[pos] != 0) ++pos;
        if (pos >= size) return false;
        ++pos;
    }
    if (flg & 0x10) { // FCOMMENT
        while (pos < size && data[pos] != 0) ++pos;
        if (pos >= size) return false;
        ++pos;
    }
    if (flg & 0x02) { // FHCRC
        pos += 2;
        if (pos > size) return false;
    }
    if (pos + 8 > size) return false;
    offsetOut = pos;
    return true;
}

std::uint64_t parseTarOctal(char const* field, std::size_t len) {
    std::uint64_t val = 0;
    std::size_t i = 0;
    while (i < len && (field[i] == ' ' || field[i] == '\0')) ++i;
    while (i < len && field[i] >= '0' && field[i] <= '7') {
        val = (val << 3) + static_cast<std::uint64_t>(field[i] - '0');
        ++i;
    }
    return val;
}

std::string tarCString(char const* field, std::size_t maxLen) {
    std::size_t len = 0;
    while (len < maxLen && field[len] != '\0') ++len;
    return std::string(field, len);
}

} // namespace

OpenVectorBootstrap& OpenVectorBootstrap::get() {
    static OpenVectorBootstrap instance;
    return instance;
}

std::filesystem::path OpenVectorBootstrap::bundledPath() const {
#ifdef GEODE_IS_WINDOWS
    constexpr char const* kName = "openvector.exe";
#else
    constexpr char const* kName = "openvector";
#endif
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "openvector" / kName;
}

std::filesystem::path OpenVectorBootstrap::locateBinary() const {
    std::error_code ec;
    auto bundled = bundledPath();
    if (std::filesystem::is_regular_file(bundled, ec) && !ec) return bundled;
    // Do not implicitly fall back to an arbitrary openvector on PATH;
    // only use the mod-managed bundled binary.
    return {};
}

bool OpenVectorBootstrap::exists() const {
    return !locateBinary().empty();
}

void OpenVectorBootstrap::uninstall() {
    std::error_code ec;
    std::filesystem::remove_all(paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "openvector", ec);
}

std::string OpenVectorBootstrap::releaseUrl() {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    return "";
#else
    return "https://registry.npmjs.org/openvector/-/openvector-0.1.6.tgz";
#endif
}

std::string OpenVectorBootstrap::archiveEntry() {
#ifdef GEODE_IS_WINDOWS
    return "package/native/win32-x64/openvector.exe";
#elif defined(GEODE_IS_MACOS)
#if defined(__aarch64__) || defined(_M_ARM64)
    return "package/native/darwin-arm64/openvector";
#else
    return "package/native/darwin-x64/openvector";
#endif
#elif defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    return "";
#else
#if defined(__aarch64__)
    return "package/native/linux-arm64/openvector";
#else
    return "package/native/linux-x64/openvector";
#endif
#endif
}

bool OpenVectorBootstrap::extractEntryFromTgz(
    std::uint8_t const* tgzData,
    std::size_t tgzSize,
    std::string const& targetEntry,
    std::vector<std::uint8_t>& outBytes,
    std::string& errorOut
) {
    outBytes.clear();
    if (!tgzData || tgzSize < 32 || targetEntry.empty()) {
        errorOut = tx("Archivo OpenVector invalido.", "Invalid OpenVector archive.");
        return false;
    }
    std::size_t deflateOffset = 0;
    if (!skipGzipHeader(tgzData, tgzSize, deflateOffset)) {
        errorOut = tx("Cabecera gzip invalida en el paquete de OpenVector.", "Invalid gzip header in OpenVector package.");
        return false;
    }
    std::size_t const deflateSize = tgzSize - deflateOffset - 8;
    if (deflateSize == 0 || deflateSize > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        errorOut = tx("Tamaño comprimido invalido en el paquete de OpenVector.", "Invalid compressed size in OpenVector package.");
        return false;
    }

    static_assert(kMaxTarUncompressedBytes <= static_cast<std::size_t>(std::numeric_limits<int>::max()));
    // Fixed-size output buffer ensures stbi_zlib_decode_noheader_buffer stops and fails
    // immediately if inflation would exceed kMaxTarUncompressedBytes (no realloc growth).
    std::unique_ptr<char[]> tarBuf(new (std::nothrow) char[kMaxTarUncompressedBytes]);
    if (!tarBuf) {
        errorOut = tx("Sin memoria suficiente para descomprimir el paquete de OpenVector.", "Not enough memory to decompress OpenVector package.");
        return false;
    }

    int const tarLen = stbi_zlib_decode_noheader_buffer(
        tarBuf.get(),
        static_cast<int>(kMaxTarUncompressedBytes),
        reinterpret_cast<char const*>(tgzData + deflateOffset),
        static_cast<int>(deflateSize));
    if (tarLen <= 0 || static_cast<std::size_t>(tarLen) > kMaxTarUncompressedBytes) {
        errorOut = tx("No se pudo descomprimir el paquete de OpenVector (o excede el limite de 128 MB).", "Could not decompress OpenVector package (or it exceeds the 128 MB limit).");
        return false;
    }
    char const* tarRaw = tarBuf.get();

    // Walk POSIX ustar 512-byte headers until we find the exact targetEntry.
    std::size_t const total = static_cast<std::size_t>(tarLen);
    std::size_t cursor = 0;
    bool found = false;
    while (cursor + 512 <= total) {
        char const* hdr = tarRaw + cursor;
        bool allZero = true;
        for (int i = 0; i < 512; ++i) {
            if (hdr[i] != 0) { allZero = false; break; }
        }
        if (allZero) break;

        std::string name = tarCString(hdr, 100);
        std::string prefix = tarCString(hdr + 345, 155);
        std::string fullName = prefix.empty() ? name : (prefix + "/" + name);
        std::uint64_t const entrySize = parseTarOctal(hdr + 124, 12);
        char const typeFlag = hdr[156];
        cursor += 512;

        if (entrySize > total - cursor) break;
        bool const isRegular = (typeFlag == '\0' || typeFlag == '0');
        if (isRegular && fullName == targetEntry) {
            if (entrySize < 256 * 1024 || entrySize > kMaxSingleBinaryBytes) {
                errorOut = fmt::format(fmt::runtime(tx("Tamaño inesperado del binario OpenVector ({} bytes).", "Unexpected OpenVector binary size ({} bytes).")), entrySize);
                return false;
            }
            outBytes.assign(
                reinterpret_cast<std::uint8_t const*>(tarRaw + cursor),
                reinterpret_cast<std::uint8_t const*>(tarRaw + cursor + entrySize));
            found = true;
            break;
        }
        std::size_t const padded = static_cast<std::size_t>((entrySize + 511ull) & ~511ull);
        if (padded > total - cursor) break;
        cursor += padded;
    }

    if (!found) {
        errorOut = fmt::format(fmt::runtime(tx("No se encontro '{}' dentro del paquete OpenVector.", "'{}' was not found inside the OpenVector package.")), targetEntry);
        return false;
    }
    return true;
}

void OpenVectorBootstrap::ensureInstalled(
    OpenVectorBootstrapProgressCb onProgress,
    OpenVectorBootstrapCompleteCb onComplete
) {
    auto existing = locateBinary();
    if (!existing.empty()) {
        if (onComplete) {
            auto pathStr = paimon::paths::toUtf8(existing);
            Loader::get()->queueInMainThread([onComplete, pathStr]() {
                if (paimon::isRuntimeShuttingDown()) return;
                if (onComplete) onComplete(true, pathStr);
            });
        }
        return;
    }

    auto destBinary = bundledPath();
    auto destDir = destBinary.parent_path();
    auto targetEntry = archiveEntry();

    paimon::menumusic::toolfetch::FetchConfig config;
    config.url = releaseUrl();
    config.unsupportedMessage = tx(
        "El motor complementario OpenVector no esta disponible en dispositivos moviles. "
        "Puedes importar archivos .svg directamente o usar los modos de imagen nativos.",
        "The OpenVector companion engine is not available on mobile devices. "
        "You can import .svg files directly or use the native image modes.");
    config.userAgent = "Paimbnails-OpenVector/1.0";
    config.timeout = std::chrono::minutes(5);
    config.resolvingMessage = tx("Conectando con OpenVector...", "Connecting to OpenVector...");
    config.downloadingVerb = tx("Descargando OpenVector... ", "Downloading OpenVector... ");
    config.downloadCap = 0.88f;
    config.minBytes = 5'000'000;
    config.httpErrorFor = [](int code) {
        return fmt::format(
            fmt::runtime(tx(
                "No se pudo descargar OpenVector ({} {}).\n"
                "Intentalo de nuevo mas tarde o instala OpenVector manualmente.",
                "Could not download OpenVector ({} {}).\n"
                "Try again later or install OpenVector manually.")),
            code < 0 ? tx("error de red", "network error") : "HTTP", code);
    };
    config.sizeErrorFor = [](std::size_t bytes) {
        return fmt::format(
            fmt::runtime(tx(
                "El paquete descargado de OpenVector es demasiado pequeño ({} bytes).",
                "The downloaded OpenVector package is too small ({} bytes).")),
            bytes);
    };

    paimon::menumusic::toolfetch::fetchToolBinary<OpenVectorBootstrapProgress>(
        std::move(config), destBinary, false, destDir,
        m_downloading, std::move(onProgress), std::move(onComplete),
        [destDir, destBinary, targetEntry](
            geode::ByteVector data,
            std::shared_ptr<OpenVectorBootstrapProgressCb> progressShared,
            std::shared_ptr<OpenVectorBootstrapCompleteCb> completeShared
        ) {
            if (progressShared && *progressShared) {
                (*progressShared)({"extracting", 0.90f, tx("Extrayendo binario OpenVector...", "Extracting OpenVector binary...")});
            }
            auto payload = std::make_shared<geode::ByteVector>(std::move(data));
            bool const spawned = paimon::ThreadTracker::get().spawn(
                [payload, destDir, destBinary, targetEntry, progressShared, completeShared] {
                    geode::utils::thread::setName("Paimon OpenVector Extract");
                    std::vector<std::uint8_t> binary;
                    std::string err;
                    bool ok = extractEntryFromTgz(
                        payload->data(), payload->size(), targetEntry, binary, err);
                    if (ok) {
                        std::error_code ec;
                        std::filesystem::create_directories(destDir, ec);
                        auto tmp = destBinary;
                        tmp += ".tmp";
                        auto writeRes = geode::utils::file::writeBinary(
                            paimon::paths::toSdkPath(tmp), binary);
                        if (!writeRes) {
                            ok = false;
                            err = fmt::format(fmt::runtime(tx("No se pudo guardar OpenVector: {}", "Could not save OpenVector: {}")), writeRes.unwrapErr());
                        } else {
                            paimon::menumusic::toolfetch::makeExecutable(tmp);
                            std::filesystem::rename(tmp, destBinary, ec);
                            if (ec) {
                                std::filesystem::remove(destBinary, ec);
                                ec.clear();
                                std::filesystem::rename(tmp, destBinary, ec);
                            }
                            if (ec) {
                                std::filesystem::remove(tmp, ec);
                                ok = false;
                                err = fmt::format(fmt::runtime(tx("No se pudo instalar OpenVector: {}", "Could not install OpenVector: {}")), ec.message());
                            }
                        }
                    }

                    auto resultPathOrErr = ok ? paimon::paths::toUtf8(destBinary) : std::move(err);
                    Loader::get()->queueInMainThread(
                        [ok, resultPathOrErr = std::move(resultPathOrErr), progressShared, completeShared]() {
                            if (paimon::isRuntimeShuttingDown()) return;
                            if (ok && progressShared && *progressShared) {
                                (*progressShared)({"done", 1.f, tx("OpenVector instalado", "OpenVector installed")});
                            }
                            if (completeShared && *completeShared) {
                                (*completeShared)(ok, resultPathOrErr);
                            }
                        });
                });
            if (!spawned && completeShared && *completeShared) {
                (*completeShared)(false, tx("El juego se esta cerrando.", "The game is closing."));
            }
        });
}

} // namespace paimon::gifimport
