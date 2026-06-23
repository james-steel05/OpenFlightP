// NetworkFetcher.cpp — JNI bridge to the Java HttpClient (M2 / Step 2)
//
// Satisfies: H-FR-01 (Remote Server Fetch branch — fetched bytes are
//            routed into the SessionCache by TileProvider after they
//            arrive here.)

#include "storage/NetworkFetcher.hpp"

#include "storage/TileTypes.hpp"

#include <android/log.h>

namespace aviation::storage {

namespace {
constexpr const char* kLogTag    = "AviationNet";
constexpr const char* kFetchName = "fetch";
// JNI signature: byte[] fetch(String)
constexpr const char* kFetchSig  = "(Ljava/lang/String;)[B";
}

NetworkFetcher::~NetworkFetcher() noexcept { detach(); }

bool NetworkFetcher::attach(JNIEnv* env, jobject client) noexcept {
    detach();
    if (env == nullptr || client == nullptr) return false;
    if (env->GetJavaVM(&jvm_) != JNI_OK) { jvm_ = nullptr; return false; }

    clientRef_ = env->NewGlobalRef(client);
    if (clientRef_ == nullptr) return false;

    jclass local = env->GetObjectClass(clientRef_);
    if (local == nullptr) { detach(); return false; }
    clientClass_ = static_cast<jclass>(env->NewGlobalRef(local));
    env->DeleteLocalRef(local);
    if (clientClass_ == nullptr) { detach(); return false; }

    fetchMethod_ = env->GetMethodID(clientClass_, kFetchName, kFetchSig);
    if (fetchMethod_ == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "HttpClient.fetch method not found");
        detach();
        return false;
    }
    return true;
}

void NetworkFetcher::detach() noexcept {
    JNIEnv* env = nullptr;
    const bool gotEnv = (jvm_ != nullptr)
            && (jvm_->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK);

    if (gotEnv) {
        if (clientClass_ != nullptr) { env->DeleteGlobalRef(clientClass_); clientClass_ = nullptr; }
        if (clientRef_   != nullptr) { env->DeleteGlobalRef(clientRef_);   clientRef_   = nullptr; }
    } else {
        clientClass_ = nullptr;
        clientRef_   = nullptr;
    }
    fetchMethod_ = nullptr;
    jvm_ = nullptr;
}

TileBlob NetworkFetcher::fetch(const std::string& url) noexcept {
    TileBlob out;
    if (!isAttached() || jvm_ == nullptr) return out;

    JNIEnv* env = nullptr;
    const jint r = jvm_->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (r != JNI_OK || env == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "GetEnv failed (rc=%d) — fetch called from wrong thread?", r);
        return out;
    }

    jstring jUrl = env->NewStringUTF(url.c_str());
    if (jUrl == nullptr) return out;

    jbyteArray jBytes = static_cast<jbyteArray>(
            env->CallObjectMethod(clientRef_, fetchMethod_, jUrl));
    env->DeleteLocalRef(jUrl);

    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        return out;
    }
    if (jBytes == nullptr) return out;

    const jsize len = env->GetArrayLength(jBytes);
    if (len <= 0 || static_cast<std::size_t>(len) > kMaxTileBytes) {
        env->DeleteLocalRef(jBytes);
        return out;
    }
    out.bytes.resize(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(jBytes, 0, len,
                            reinterpret_cast<jbyte*>(out.bytes.data()));
    env->DeleteLocalRef(jBytes);
    out.lastAccess = std::chrono::steady_clock::now();
    return out;
}

} // namespace aviation::storage
