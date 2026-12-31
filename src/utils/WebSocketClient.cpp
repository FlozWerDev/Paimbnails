#include "WebSocketClient.hpp"

#include <atomic>
#include <cstdint>
#include <utility>

#ifdef GEODE_IS_WINDOWS
#include <Geode/Geode.hpp>
#include <Geode/utils/string.hpp>
#include "ThreadTracker.hpp"
#include "Localization.hpp"
#include "../core/BanGate.hpp"
#include "../core/RuntimeLifecycle.hpp"

#include <Windows.h>
#include <winhttp.h>

#include <array>
#include <algorithm>
#include <mutex>
#include <condition_variable>
#include <deque>
#elif defined(GEODE_IS_ANDROID)
#include <Geode/Geode.hpp>
#include "Base64.hpp"
#include "Localization.hpp"
#include "ThreadTracker.hpp"
#include "WebSocketFraming.hpp"
#include "../core/BanGate.hpp"
#include "../core/RuntimeLifecycle.hpp"

#include <cocos2d.h>
#include <Geode/cocos/platform/android/jni/JniHelper.h>
#include <jni.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <random>
#include <string>
#include <vector>
#endif

namespace paimon::net {

#ifdef GEODE_IS_WINDOWS

namespace {

constexpr size_t kMaxMessageSize = 512 * 1024;

std::wstring wide(std::string const& text) {
    return geode::utils::string::utf8ToWide(text);
}

} // namespace

struct WebSocketClient::Impl : std::enable_shared_from_this<Impl> {
    Options options;
    OpenCallback onOpen;
    MessageCallback onMessage;
    CloseCallback onClose;

    std::atomic_bool cancelled = false;
    std::atomic_bool done = false;
    std::atomic_bool open = false;
    std::atomic_bool senderFinished = false;
    std::atomic_bool receiverFinished = false;
    std::uint64_t authorization = 0;
    // callbacks are main-thread only; workers queue gated deliveries instead
    // of running UI-owning callbacks on the network thread.
    std::atomic<HINTERNET> session = nullptr;
    std::atomic<HINTERNET> connection = nullptr;
    std::atomic<HINTERNET> request = nullptr;
    std::atomic<HINTERNET> socket = nullptr;
    std::mutex handleMutex;
    std::mutex queueMutex;
    std::condition_variable ready;
    std::deque<std::string> outgoing;
    size_t queuedBytes = 0;

    static std::mutex& registryMutex() {
        static auto* mutex = new std::mutex();
        return *mutex;
    }

    static auto& registry() {
        static auto* connections = new std::vector<std::weak_ptr<Impl>>;
        return *connections;
    }

    std::string error(char const* message, DWORD code = GetLastError()) const {
        return options.label.empty()
            ? message + std::string(" (") + std::to_string(code) + ")"
            : message + std::string(" ") + options.label + " (" + std::to_string(code) + ")";
    }

    static void closeHandle(std::atomic<HINTERNET>& slot) {
        if (auto handle = slot.exchange(nullptr)) WinHttpCloseHandle(handle);
    }

    void closeHandles() {
        std::lock_guard lock(handleMutex);
        closeHandle(socket);
        closeHandle(request);
        closeHandle(connection);
        closeHandle(session);
    }

    void closeHandlesIfBothFinished() {
        if (!senderFinished.load(std::memory_order_acquire) ||
            !receiverFinished.load(std::memory_order_acquire)) {
            return;
        }
        closeHandles();
    }

    void markSenderFinished() {
        senderFinished.store(true, std::memory_order_release);
        closeHandlesIfBothFinished();
    }

    void markReceiverFinished() {
        receiverFinished.store(true, std::memory_order_release);
        closeHandlesIfBothFinished();
    }

    bool publish(std::atomic<HINTERNET>& slot, HINTERNET handle) {
        std::lock_guard lock(handleMutex);
        if (done) {
            WinHttpCloseHandle(handle);
            return false;
        }
        slot = handle;
        return true;
    }

    void disconnect() {
        cancelled = true;
        open = false;
        onOpen = {};
        onMessage = {};
        onClose = {};
        {
            std::lock_guard lock(queueMutex);
            done = true;
            outgoing.clear();
            queuedBytes = 0;
        }
        ready.notify_all();
    }

    void finish(std::string reason) {
        open = false;
        {
            std::lock_guard lock(queueMutex);
            if (done.exchange(true)) return;
        }
        ready.notify_all();
        if (cancelled || paimon::isRuntimeShuttingDown()) return;
        auto self = shared_from_this();
        geode::Loader::get()->queueInMainThread([self, reason = std::move(reason)]() mutable {
            if (self->cancelled || paimon::isRuntimeShuttingDown()) return;
            auto cb = self->onClose;
            if (cb) cb(std::move(reason));
        });
    }

    bool enqueue(std::string const& message) {
        constexpr size_t kMaxQueuedMessages = 128;
        constexpr size_t kMaxQueuedBytes = 512 * 1024;
        if (message.size() > kMaxQueuedBytes) return false;
        {
            std::lock_guard lock(queueMutex);
            if (done || !open || outgoing.size() >= kMaxQueuedMessages ||
                message.size() > kMaxQueuedBytes - queuedBytes) return false;
            outgoing.push_back(message);
            queuedBytes += message.size();
        }
        ready.notify_one();
        return true;
    }

    void sendLoop() {
        // no queue lock spans winhttp: slow sends/closes never block the
        // game thread, including during reconnects.
        try {
            for (;;) {
                std::string message;
                {
                    std::unique_lock lock(queueMutex);
                    ready.wait(lock, [this] { return done || !outgoing.empty(); });
                    if (done) break;
                    message = std::move(outgoing.front());
                    outgoing.pop_front();
                    queuedBytes -= message.size();
                }
                auto handle = socket.load();
                if (!handle) break;
                auto result = WinHttpWebSocketSend(handle, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                    message.data(), static_cast<DWORD>(message.size()));
                if (result != NO_ERROR) {
                    finish(error(paimon::loc::tx("No se pudo enviar a", "Could not send to"), result));
                    break;
                }
            }
        } catch (...) {
            finish(paimon::loc::tx("Error al enviar por WebSocket", "WebSocket send failed"));
        }
        auto handle = socket.load();
        if (handle && !receiverFinished.load(std::memory_order_acquire)) {
            WinHttpWebSocketShutdown(handle, 1000, nullptr, 0);
        }
        markSenderFinished();
    }

    void run() {
        struct ReceiverGuard {
            Impl* self;
            ~ReceiverGuard() { self->markReceiverFinished(); }
        } receiverGuard{this};
        auto fail = [this](char const* message) {
            finish(error(message));
        };

        auto newSession = WinHttpOpen(
            L"Paimbnails Level Requests",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0
        );
        if (!newSession) return fail(paimon::loc::tx("No se pudo iniciar WinHTTP para", "Could not initialize WinHTTP for"));
        if (!publish(session, newSession)) return;

        WinHttpSetTimeouts(newSession, 15000, 15000, 5000, 0);
        auto newConnection = WinHttpConnect(
            newSession, wide(options.host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!newConnection) return fail(paimon::loc::tx("No se pudo conectar con", "Could not connect to"));
        if (!publish(connection, newConnection)) return;

        auto newRequest = WinHttpOpenRequest(
            newConnection,
            L"GET",
            wide(options.path).c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            WINHTTP_FLAG_SECURE
        );
        if (!newRequest) return fail(paimon::loc::tx("No se pudo crear el WebSocket de", "Could not create WebSocket for"));
        if (!publish(request, newRequest)) return;

        if (!WinHttpSetOption(newRequest, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0)) {
            return fail(paimon::loc::tx("No acepto el upgrade WebSocket", "WebSocket upgrade rejected"));
        }
        for (auto const& [name, value] : options.headers) {
            auto header = wide(name + ": " + value);
            if (!WinHttpAddRequestHeaders(
                    newRequest,
                    header.c_str(),
                    static_cast<DWORD>(header.size()),
                    WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
                return fail(paimon::loc::tx("No pudo agregar las credenciales de", "Could not add credentials for"));
            }
        }
        if (!WinHttpSendRequest(
            newRequest,
            WINHTTP_NO_ADDITIONAL_HEADERS,
            0,
            WINHTTP_NO_REQUEST_DATA,
            0,
            0,
            0
        )) {
            return fail(paimon::loc::tx("No se pudo enviar el handshake a", "Could not send handshake to"));
        }
        if (!WinHttpReceiveResponse(newRequest, nullptr)) {
            return fail(paimon::loc::tx("No hubo respuesta al handshake de", "No handshake response from"));
        }

        auto newSocket = WinHttpWebSocketCompleteUpgrade(newRequest, 0);
        if (!newSocket) return fail(paimon::loc::tx("No se pudo completar el WebSocket de", "Could not complete WebSocket for"));
        if (!publish(socket, newSocket)) return;
        {
            std::lock_guard lock(handleMutex);
            closeHandle(request);
        }
        if (done) return;

        open = true;
        if (!cancelled && !paimon::isRuntimeShuttingDown()) {
            auto self = shared_from_this();
            geode::Loader::get()->queueInMainThread([self] {
                if (self->cancelled || paimon::isRuntimeShuttingDown()) return;
                if (paimon::ban::networkAuthorization() != self->authorization) {
                    self->disconnect();
                    return;
                }
                auto cb = self->onOpen;
                if (cb) cb();
            });
        }

        std::array<char, 8192> buffer{};
        std::string message;
        while (!done) {
            DWORD bytesRead = 0;
            WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
            DWORD result = WinHttpWebSocketReceive(
                newSocket,
                buffer.data(),
                static_cast<DWORD>(buffer.size()),
                &bytesRead,
                &type
            );
            if (done) return;
            if (result != NO_ERROR) {
                return finish(error(paimon::loc::tx("Se corto la conexion con", "Connection lost with"), result));
            }
            if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return finish({});
            if (type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE
                || type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
                message.clear();
                continue;
            }

            message.append(buffer.data(), bytesRead);
            if (message.size() > kMaxMessageSize) {
                return finish(error(paimon::loc::tx("Mensaje demasiado grande de", "Message too large from"), 0));
            }
            if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
                if (!cancelled && !paimon::isRuntimeShuttingDown()) {
                    auto self = shared_from_this();
                    geode::Loader::get()->queueInMainThread([self, message = std::move(message)]() mutable {
                        if (self->cancelled || paimon::isRuntimeShuttingDown()) return;
                        if (paimon::ban::networkAuthorization() != self->authorization) {
                            self->disconnect();
                            return;
                        }
                        auto cb = self->onMessage;
                        if (cb) cb(std::move(message));
                    });
                }
                message.clear();
            }
        }
        finish({});
    }
};

#elif defined(GEODE_IS_ANDROID)

namespace {

constexpr size_t kMaxMessageSize = 512 * 1024;
constexpr size_t kMaxHandshakeBytes = 16 * 1024;
constexpr int kSocketTimeoutMs = 500;
constexpr int kHandshakeTimeoutSec = 15;

struct JniThreadEnv {
    JavaVM* vm = nullptr;
    JNIEnv* env = nullptr;
    bool attached = false;

    JniThreadEnv() {
        vm = cocos2d::JniHelper::getJavaVM();
        if (!vm) return;
        jint status = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (status == JNI_OK && env) {
            return;
        }
        if (status == JNI_EDETACHED) {
            if (vm->AttachCurrentThread(&env, nullptr) == JNI_OK && env) {
                attached = true;
            } else {
                env = nullptr;
            }
        } else {
            env = nullptr;
        }
    }

    ~JniThreadEnv() {
        if (attached && vm) {
            vm->DetachCurrentThread();
        }
    }

    JniThreadEnv(JniThreadEnv const&) = delete;
    JniThreadEnv& operator=(JniThreadEnv const&) = delete;
};

void clearJniException(JNIEnv* env) {
    if (env && env->ExceptionCheck()) {
        env->ExceptionClear();
    }
}

bool isJniExceptionInstanceOf(JNIEnv* env, jclass targetClass) {
    if (!env || !env->ExceptionCheck()) return false;
    jthrowable ex = env->ExceptionOccurred();
    env->ExceptionClear();
    if (!ex) return false;
    bool const match = targetClass && env->IsInstanceOf(ex, targetClass) == JNI_TRUE;
    env->DeleteLocalRef(ex);
    return match;
}

std::string randomWebSocketKey() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<int> dist(0, 255);
    std::vector<uint8_t> bytes(16);
    for (auto& b : bytes) b = static_cast<uint8_t>(dist(gen));
    return paimon::base64Encode(bytes);
}

std::array<uint8_t, 4> randomMaskKey() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<int> dist(0, 255);
    return {
        static_cast<uint8_t>(dist(gen)),
        static_cast<uint8_t>(dist(gen)),
        static_cast<uint8_t>(dist(gen)),
        static_cast<uint8_t>(dist(gen)),
    };
}

} // namespace

struct WebSocketClient::Impl : std::enable_shared_from_this<Impl> {
    struct OutgoingFrame {
        ws::Opcode opcode = ws::Opcode::Text;
        std::string payload;
    };

    Options options;
    OpenCallback onOpen;
    MessageCallback onMessage;
    CloseCallback onClose;

    std::atomic_bool cancelled = false;
    std::atomic_bool done = false;
    std::atomic_bool open = false;
    std::atomic_bool senderFinished = false;
    std::atomic_bool receiverFinished = false;
    std::uint64_t authorization = 0;

    std::mutex handleMutex;
    jobject socketRef = nullptr;   // GlobalRef
    jobject outRef = nullptr;      // GlobalRef
    jmethodID closeMid = nullptr;
    jmethodID writeMid = nullptr;
    jmethodID flushMid = nullptr;
    bool socketClosed = false;
    bool refsReleased = false;

    std::mutex queueMutex;
    std::condition_variable ready;
    std::deque<OutgoingFrame> outgoing;
    size_t queuedBytes = 0;

    static std::mutex& registryMutex() {
        static auto* mutex = new std::mutex();
        return *mutex;
    }

    static auto& registry() {
        static auto* connections = new std::vector<std::weak_ptr<Impl>>;
        return *connections;
    }

    std::string error(char const* message) const {
        return options.label.empty()
            ? std::string(message)
            : std::string(message) + " " + options.label;
    }

    void closeSocketNow() {
        jobject sockLocal = nullptr;
        jmethodID closeId = nullptr;
        {
            std::lock_guard lock(handleMutex);
            if (socketClosed || !socketRef || !closeMid) return;
            socketClosed = true;
            sockLocal = socketRef;
            closeId = closeMid;
            JniThreadEnv jni;
            if (jni.env) {
                jni.env->CallVoidMethod(sockLocal, closeId);
                clearJniException(jni.env);
            }
        }
    }

    void releaseRefsIfBothFinished(JNIEnv* env) {
        jobject sockToDel = nullptr;
        jobject outToDel = nullptr;
        jmethodID closeId = nullptr;
        bool shouldClose = false;
        {
            std::lock_guard lock(handleMutex);
            if (refsReleased) return;
            if (!senderFinished.load(std::memory_order_acquire) ||
                !receiverFinished.load(std::memory_order_acquire)) {
                return;
            }
            refsReleased = true;
            sockToDel = socketRef;
            outToDel = outRef;
            closeId = closeMid;
            shouldClose = !socketClosed && sockToDel && closeId;
            socketClosed = true;
            socketRef = nullptr;
            outRef = nullptr;
            closeMid = nullptr;
            writeMid = nullptr;
            flushMid = nullptr;
        }
        auto cleanup = [&](JNIEnv* e) {
            if (!e) return;
            if (shouldClose && sockToDel && closeId) {
                e->CallVoidMethod(sockToDel, closeId);
                clearJniException(e);
            }
            if (outToDel) e->DeleteGlobalRef(outToDel);
            if (sockToDel) e->DeleteGlobalRef(sockToDel);
        };
        if (env) {
            cleanup(env);
        } else if (sockToDel || outToDel) {
            JniThreadEnv jni;
            cleanup(jni.env);
        }
    }

    void markSenderFinished(JNIEnv* env) {
        senderFinished.store(true, std::memory_order_release);
        releaseRefsIfBothFinished(env);
    }

    void markReceiverFinished(JNIEnv* env) {
        receiverFinished.store(true, std::memory_order_release);
        releaseRefsIfBothFinished(env);
    }

    void disconnect() {
        cancelled = true;
        open = false;
        onOpen = {};
        onMessage = {};
        onClose = {};
        {
            std::lock_guard lock(queueMutex);
            done = true;
            outgoing.clear();
            queuedBytes = 0;
        }
        ready.notify_all();
        closeSocketNow();
    }

    void finish(std::string reason) {
        open = false;
        {
            std::lock_guard lock(queueMutex);
            if (done.exchange(true)) return;
        }
        ready.notify_all();
        closeSocketNow();
        if (cancelled || paimon::isRuntimeShuttingDown()) return;
        auto self = shared_from_this();
        geode::Loader::get()->queueInMainThread([self, reason = std::move(reason)]() mutable {
            if (self->cancelled || paimon::isRuntimeShuttingDown()) return;
            auto cb = self->onClose;
            if (cb) cb(std::move(reason));
        });
    }

    bool enqueueFrame(ws::Opcode opcode, std::string message) {
        constexpr size_t kMaxQueuedMessages = 128;
        constexpr size_t kMaxQueuedBytes = 512 * 1024;
        if (message.size() > kMaxQueuedBytes) return false;
        {
            std::lock_guard lock(queueMutex);
            if (done || (opcode == ws::Opcode::Text && !open) ||
                outgoing.size() >= kMaxQueuedMessages ||
                message.size() > kMaxQueuedBytes - queuedBytes) {
                return false;
            }
            outgoing.push_back({opcode, std::move(message)});
            queuedBytes += outgoing.back().payload.size();
        }
        ready.notify_one();
        return true;
    }

    bool enqueue(std::string const& message) {
        return enqueueFrame(ws::Opcode::Text, message);
    }

    bool writeRawBytes(JNIEnv* env, jobject outStream, jmethodID writeId, jmethodID flushId,
                       uint8_t const* data, size_t len, jbyteArray& scratch, size_t& scratchCap) {
        if (!env || !outStream || !writeId) return false;
        if (len > scratchCap) {
            if (scratch) env->DeleteLocalRef(scratch);
            scratch = env->NewByteArray(static_cast<jsize>(len));
            if (!scratch || env->ExceptionCheck()) {
                clearJniException(env);
                scratch = nullptr;
                scratchCap = 0;
                return false;
            }
            scratchCap = len;
        }
        env->SetByteArrayRegion(scratch, 0, static_cast<jsize>(len), reinterpret_cast<jbyte const*>(data));
        if (env->ExceptionCheck()) {
            clearJniException(env);
            return false;
        }
        env->CallVoidMethod(outStream, writeId, scratch, static_cast<jint>(0), static_cast<jint>(len));
        if (env->ExceptionCheck()) {
            clearJniException(env);
            return false;
        }
        if (flushId) {
            env->CallVoidMethod(outStream, flushId);
            if (env->ExceptionCheck()) {
                clearJniException(env);
                return false;
            }
        }
        return true;
    }

    void sendLoop() {
        JniThreadEnv jni;
        JNIEnv* env = jni.env;
        struct SenderGuard {
            Impl* self;
            JNIEnv* env;
            ~SenderGuard() { self->markSenderFinished(env); }
        } senderGuard{this, env};

        jbyteArray scratch = nullptr;
        size_t scratchCap = 0;

        try {
            for (;;) {
                OutgoingFrame frame;
                {
                    std::unique_lock lock(queueMutex);
                    ready.wait(lock, [this] { return done || (open && !outgoing.empty()); });
                    if (done) break;
                    frame = std::move(outgoing.front());
                    outgoing.pop_front();
                    queuedBytes -= frame.payload.size();
                }

                if (!env) {
                    finish(error(paimon::loc::tx("JNI no disponible para", "JNI unavailable for")));
                    break;
                }

                jobject outLocal = nullptr;
                jmethodID writeId = nullptr;
                jmethodID flushId = nullptr;
                {
                    std::lock_guard lock(handleMutex);
                    if (done || socketClosed || !outRef || !writeMid) break;
                    outLocal = env->NewLocalRef(outRef);
                    writeId = writeMid;
                    flushId = flushMid;
                }
                if (!outLocal) break;

                auto encoded = ws::encodeClientFrame(frame.opcode, frame.payload, randomMaskKey());
                bool const ok = writeRawBytes(env, outLocal, writeId, flushId,
                                              encoded.data(), encoded.size(), scratch, scratchCap);
                env->DeleteLocalRef(outLocal);
                if (!ok) {
                    if (!done) {
                        finish(error(paimon::loc::tx("No se pudo enviar a", "Could not send to")));
                    }
                    break;
                }
            }
        } catch (...) {
            finish(paimon::loc::tx("Error al enviar por WebSocket", "WebSocket send failed"));
        }

        if (env && scratch) {
            env->DeleteLocalRef(scratch);
        }
    }

    void run() {
        JniThreadEnv jni;
        JNIEnv* env = jni.env;
        struct ReceiverGuard {
            Impl* self;
            JNIEnv* env;
            ~ReceiverGuard() { self->markReceiverFinished(env); }
        } receiverGuard{this, env};

        if (!env) {
            finish(error(paimon::loc::tx("JNI no disponible para", "JNI unavailable for")));
            return;
        }

        jobject sockLocal = nullptr;
        jobject inLocal = nullptr;
        jobject outLocal = nullptr;
        jclass timeoutCls = nullptr;
        jbyteArray scratch = nullptr;

        auto cleanupLocals = [&] {
            if (scratch) { env->DeleteLocalRef(scratch); scratch = nullptr; }
            if (timeoutCls) { env->DeleteLocalRef(timeoutCls); timeoutCls = nullptr; }
            if (inLocal) { env->DeleteLocalRef(inLocal); inLocal = nullptr; }
            if (outLocal) { env->DeleteLocalRef(outLocal); outLocal = nullptr; }
            if (sockLocal) { env->DeleteLocalRef(sockLocal); sockLocal = nullptr; }
        };

        auto fail = [&](char const* message) {
            clearJniException(env);
            cleanupLocals();
            finish(error(message));
        };

        jclass factoryCls = env->FindClass("javax/net/ssl/SSLSocketFactory");
        if (!factoryCls || env->ExceptionCheck()) {
            if (factoryCls) env->DeleteLocalRef(factoryCls);
            return fail(paimon::loc::tx("SSL no disponible para", "SSL unavailable for"));
        }
        jmethodID getDefault = env->GetStaticMethodID(
            factoryCls, "getDefault", "()Ljavax/net/ssl/SSLSocketFactory;");
        if (!getDefault || env->ExceptionCheck()) {
            env->DeleteLocalRef(factoryCls);
            return fail(paimon::loc::tx("SSL getDefault no disponible para", "SSL getDefault unavailable for"));
        }
        jobject factory = env->CallStaticObjectMethod(factoryCls, getDefault);
        env->DeleteLocalRef(factoryCls);
        if (!factory || env->ExceptionCheck()) {
            if (factory) env->DeleteLocalRef(factory);
            return fail(paimon::loc::tx("No se pudo crear SSLSocketFactory para", "Could not create SSLSocketFactory for"));
        }

        jclass factoryObjCls = env->GetObjectClass(factory);
        jmethodID createSocket = env->GetMethodID(
            factoryObjCls, "createSocket", "(Ljava/lang/String;I)Ljava/net/Socket;");
        if (!createSocket || env->ExceptionCheck()) {
            env->DeleteLocalRef(factoryObjCls);
            env->DeleteLocalRef(factory);
            return fail(paimon::loc::tx("SSL createSocket no disponible para", "SSL createSocket unavailable for"));
        }
        jstring hostStr = env->NewStringUTF(options.host.c_str());
        sockLocal = env->CallObjectMethod(factory, createSocket, hostStr, static_cast<jint>(443));
        env->DeleteLocalRef(hostStr);
        env->DeleteLocalRef(factoryObjCls);
        env->DeleteLocalRef(factory);
        if (!sockLocal || env->ExceptionCheck()) {
            return fail(paimon::loc::tx("No se pudo conectar por TLS con", "Could not connect over TLS to"));
        }

        jclass sockCls = env->GetObjectClass(sockLocal);
        jmethodID localCloseMid = env->GetMethodID(sockCls, "close", "()V");
        jmethodID setSoTimeoutMid = env->GetMethodID(sockCls, "setSoTimeout", "(I)V");
        jmethodID getInputMid = env->GetMethodID(sockCls, "getInputStream", "()Ljava/io/InputStream;");
        jmethodID getOutputMid = env->GetMethodID(sockCls, "getOutputStream", "()Ljava/io/OutputStream;");
        if (!localCloseMid || !setSoTimeoutMid || !getInputMid || !getOutputMid || env->ExceptionCheck()) {
            env->DeleteLocalRef(sockCls);
            return fail(paimon::loc::tx("No se pudo preparar el socket TLS de", "Could not prepare TLS socket for"));
        }
        env->CallVoidMethod(sockLocal, setSoTimeoutMid, static_cast<jint>(kSocketTimeoutMs));
        clearJniException(env);

        inLocal = env->CallObjectMethod(sockLocal, getInputMid);
        outLocal = env->CallObjectMethod(sockLocal, getOutputMid);
        env->DeleteLocalRef(sockCls);
        if (!inLocal || !outLocal || env->ExceptionCheck()) {
            return fail(paimon::loc::tx("No se pudieron abrir streams TLS para", "Could not open TLS streams for"));
        }

        jclass inCls = env->GetObjectClass(inLocal);
        jclass outCls = env->GetObjectClass(outLocal);
        jmethodID readMid = env->GetMethodID(inCls, "read", "([BII)I");
        jmethodID localWriteMid = env->GetMethodID(outCls, "write", "([BII)V");
        jmethodID localFlushMid = env->GetMethodID(outCls, "flush", "()V");
        env->DeleteLocalRef(inCls);
        env->DeleteLocalRef(outCls);
        timeoutCls = env->FindClass("java/net/SocketTimeoutException");
        scratch = env->NewByteArray(8192);
        if (!readMid || !localWriteMid || !timeoutCls || !scratch || env->ExceptionCheck()) {
            return fail(paimon::loc::tx("No se pudo inicializar TLS para", "Could not initialize TLS for"));
        }
        clearJniException(env);

        // Publish global refs for disconnect() and sendLoop().
        {
            std::lock_guard lock(handleMutex);
            if (done) {
                env->CallVoidMethod(sockLocal, localCloseMid);
                clearJniException(env);
                cleanupLocals();
                return;
            }
            socketRef = env->NewGlobalRef(sockLocal);
            outRef = env->NewGlobalRef(outLocal);
            closeMid = localCloseMid;
            writeMid = localWriteMid;
            flushMid = localFlushMid;
        }
        if (!socketRef || !outRef) {
            return fail(paimon::loc::tx("Sin memoria JNI para", "Out of JNI memory for"));
        }

        // Perform RFC 6455 HTTP Upgrade handshake.
        std::string const secKey = randomWebSocketKey();
        std::string const expectedAccept = ws::computeAcceptKey(secKey);
        std::string const upgradeReq = ws::makeUpgradeRequest(
            options.host, options.path, secKey, options.headers);

        size_t reqScratchCap = 8192;
        if (!writeRawBytes(env, outLocal, localWriteMid, localFlushMid,
                           reinterpret_cast<uint8_t const*>(upgradeReq.data()),
                           upgradeReq.size(), scratch, reqScratchCap)) {
            return fail(paimon::loc::tx("No se pudo enviar el handshake a", "Could not send handshake to"));
        }

        auto const handshakeDeadline = std::chrono::steady_clock::now()
            + std::chrono::seconds(kHandshakeTimeoutSec);
        std::string responseBuf;
        responseBuf.reserve(1024);
        size_t headerEnd = std::string::npos;
        std::array<jbyte, 8192> chunk{};

        while (!done && headerEnd == std::string::npos) {
            if (std::chrono::steady_clock::now() >= handshakeDeadline) {
                return fail(paimon::loc::tx("Timeout en el handshake de", "Handshake timeout with"));
            }
            jint n = env->CallIntMethod(inLocal, readMid, scratch, static_cast<jint>(0), static_cast<jint>(4096));
            if (env->ExceptionCheck()) {
                if (isJniExceptionInstanceOf(env, timeoutCls)) continue;
                return fail(paimon::loc::tx("No hubo respuesta al handshake de", "No handshake response from"));
            }
            if (n <= 0) {
                return fail(paimon::loc::tx("Conexion cerrada en handshake de", "Connection closed during handshake with"));
            }
            env->GetByteArrayRegion(scratch, 0, n, chunk.data());
            if (env->ExceptionCheck()) {
                return fail(paimon::loc::tx("Error leyendo handshake de", "Error reading handshake from"));
            }
            if (responseBuf.size() + static_cast<size_t>(n) > kMaxHandshakeBytes) {
                return fail(paimon::loc::tx("Handshake demasiado grande de", "Handshake too large from"));
            }
            responseBuf.append(reinterpret_cast<char const*>(chunk.data()), static_cast<size_t>(n));
            headerEnd = responseBuf.find("\r\n\r\n");
        }
        if (done) {
            cleanupLocals();
            return;
        }

        std::string_view headersView(responseBuf.data(), headerEnd + 2);
        if (!ws::validateUpgradeResponse(headersView, expectedAccept)) {
            return fail(paimon::loc::tx("Upgrade WebSocket rechazado por", "WebSocket upgrade rejected by"));
        }

        ws::FrameDecoder decoder;
        if (headerEnd + 4 < responseBuf.size()) {
            auto const* extra = reinterpret_cast<uint8_t const*>(responseBuf.data() + headerEnd + 4);
            size_t const extraLen = responseBuf.size() - (headerEnd + 4);
            if (!decoder.feed(extra, extraLen)) {
                return fail(paimon::loc::tx("Buffer WebSocket lleno en", "WebSocket buffer full for"));
            }
        }
        responseBuf.clear();
        responseBuf.shrink_to_fit();

        open = true;
        ready.notify_all();
        if (!cancelled && !paimon::isRuntimeShuttingDown()) {
            auto self = shared_from_this();
            geode::Loader::get()->queueInMainThread([self] {
                if (self->cancelled || paimon::isRuntimeShuttingDown()) return;
                if (paimon::ban::networkAuthorization() != self->authorization) {
                    self->disconnect();
                    return;
                }
                auto cb = self->onOpen;
                if (cb) cb();
            });
        }

        bool assemblingText = false;
        std::string textMessage;
        ws::DecodedFrame frame;

        auto drainFrames = [&]() -> bool {
            for (;;) {
                auto step = decoder.nextFrame(frame, kMaxMessageSize);
                if (step == ws::FrameDecoder::StepResult::NeedMore) return true;
                if (step == ws::FrameDecoder::StepResult::ProtocolError) {
                    fail(paimon::loc::tx("Error de protocolo WebSocket de", "WebSocket protocol error from"));
                    return false;
                }

                switch (frame.opcode) {
                    case ws::Opcode::Text:
                        if (frame.fin) {
                            assemblingText = false;
                            textMessage.clear();
                            if (!cancelled && !paimon::isRuntimeShuttingDown()) {
                                auto self = shared_from_this();
                                geode::Loader::get()->queueInMainThread([self, msg = std::move(frame.payload)]() mutable {
                                    if (self->cancelled || paimon::isRuntimeShuttingDown()) return;
                                    if (paimon::ban::networkAuthorization() != self->authorization) {
                                        self->disconnect();
                                        return;
                                    }
                                    auto cb = self->onMessage;
                                    if (cb) cb(std::move(msg));
                                });
                            }
                        } else {
                            assemblingText = true;
                            textMessage = std::move(frame.payload);
                        }
                        break;
                    case ws::Opcode::Continuation:
                        if (!assemblingText) break;
                        if (textMessage.size() + frame.payload.size() > kMaxMessageSize) {
                            fail(paimon::loc::tx("Mensaje demasiado grande de", "Message too large from"));
                            return false;
                        }
                        textMessage.append(frame.payload);
                        if (frame.fin) {
                            assemblingText = false;
                            if (!cancelled && !paimon::isRuntimeShuttingDown()) {
                                auto self = shared_from_this();
                                geode::Loader::get()->queueInMainThread([self, msg = std::move(textMessage)]() mutable {
                                    if (self->cancelled || paimon::isRuntimeShuttingDown()) return;
                                    if (paimon::ban::networkAuthorization() != self->authorization) {
                                        self->disconnect();
                                        return;
                                    }
                                    auto cb = self->onMessage;
                                    if (cb) cb(std::move(msg));
                                });
                            }
                            textMessage.clear();
                        }
                        break;
                    case ws::Opcode::Binary:
                        assemblingText = false;
                        textMessage.clear();
                        break;
                    case ws::Opcode::Ping:
                        if (frame.payload.size() <= 125) {
                            enqueueFrame(ws::Opcode::Pong, frame.payload);
                        }
                        break;
                    case ws::Opcode::Pong:
                        break;
                    case ws::Opcode::Close:
                        cleanupLocals();
                        finish({});
                        return false;
                    default:
                        break;
                }
            }
        };

        if (!drainFrames()) return;

        while (!done) {
            if (env->PushLocalFrame(16) != 0) {
                return fail(paimon::loc::tx("Sin memoria JNI en", "Out of JNI memory for"));
            }
            jint bytesRead = env->CallIntMethod(
                inLocal, readMid, scratch, static_cast<jint>(0), static_cast<jint>(chunk.size()));
            bool timedOut = false;
            bool hadError = false;
            if (env->ExceptionCheck()) {
                if (isJniExceptionInstanceOf(env, timeoutCls)) {
                    timedOut = true;
                } else {
                    hadError = true;
                }
            }
            if (!timedOut && !hadError && bytesRead > 0) {
                env->GetByteArrayRegion(scratch, 0, bytesRead, chunk.data());
                if (env->ExceptionCheck()) {
                    clearJniException(env);
                    hadError = true;
                }
            }
            env->PopLocalFrame(nullptr);

            if (done) break;
            if (timedOut) continue;
            if (hadError || bytesRead <= 0) {
                return fail(paimon::loc::tx("Se corto la conexion con", "Connection lost with"));
            }
            if (!decoder.feed(reinterpret_cast<uint8_t const*>(chunk.data()), static_cast<size_t>(bytesRead))) {
                return fail(paimon::loc::tx("Mensaje demasiado grande de", "Message too large from"));
            }
            if (!drainFrames()) return;
        }

        cleanupLocals();
        finish({});
    }
};

#else

struct WebSocketClient::Impl {};

#endif

WebSocketClient::WebSocketClient() = default;

WebSocketClient::~WebSocketClient() { disconnect(); }

bool WebSocketClient::connect(
    Options options,
    OpenCallback onOpen,
    MessageCallback onMessage,
    CloseCallback onClose
) {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
    disconnect();
    if (paimon::isRuntimeShuttingDown() || paimon::ThreadTracker::get().isShuttingDown()) return false;
    auto const authorization = paimon::ban::networkAuthorization();
    if (!authorization) return false;
    auto impl = std::make_shared<Impl>();
    impl->authorization = authorization;
    impl->options = std::move(options);
    impl->onOpen = std::move(onOpen);
    impl->onMessage = std::move(onMessage);
    impl->onClose = std::move(onClose);
    {
        std::lock_guard<std::mutex> regLock(Impl::registryMutex());
        auto& registry = Impl::registry();
        std::erase_if(registry, [](auto const& weak) { return weak.expired(); });
        registry.push_back(impl);
    }
    m_impl = impl;
    // start the closer first: cancellation mid-handshake always has a worker
    // to release handles and wake the reader.
    try {
        if (!paimon::ThreadTracker::get().spawnWithPolicy(
                "PaimonWS Send",
                paimon::ThreadTracker::ShutdownPolicy::BestEffort,
                [impl] { impl->sendLoop(); })) {
            disconnect();
            return false;
        }
        if (!paimon::ThreadTracker::get().spawnWithPolicy(
                "PaimonWS Recv",
                paimon::ThreadTracker::ShutdownPolicy::BestEffort,
                [impl] {
                    try { impl->run(); }
                    catch (...) { impl->finish(paimon::loc::tx("Error al recibir por WebSocket", "WebSocket receive failed")); }
                })) {
            disconnect();
            return false;
        }
    } catch (...) {
        disconnect();
        return false;
    }
    return true;
#else
    (void)options;
    (void)onOpen;
    (void)onMessage;
    (void)onClose;
    return false;
#endif
}

void WebSocketClient::disconnect() {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
    if (m_impl) m_impl->disconnect();
    m_impl.reset();
#endif
}

bool WebSocketClient::send(std::string const& message) {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
    if (m_impl && paimon::ban::networkAuthorization() != m_impl->authorization) {
        disconnect();
        return false;
    }
    return m_impl && m_impl->enqueue(message);
#else
    (void)message;
    return false;
#endif
}

bool WebSocketClient::isOpen() const {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
    return m_impl && !m_impl->done && m_impl->open;
#else
    return false;
#endif
}

void WebSocketClient::shutdownAll() {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
    std::vector<std::weak_ptr<Impl>> snapshot;
    {
        std::lock_guard<std::mutex> regLock(Impl::registryMutex());
        snapshot.swap(Impl::registry());
    }
    for (auto const& weak : snapshot) {
        if (auto impl = weak.lock()) impl->disconnect();
    }
#endif
}

} // namespace paimon::net
