// NetworkFetcher.hpp — JNI bridge to the Java HttpClient (M2 / Step 2)
//
// Satisfies: H-FR-01 (Remote Server Fetch branch)

#pragma once

#include <jni.h>
#include <string>

#include "storage/TileTypes.hpp"

namespace aviation::storage {

class NetworkFetcher {
public:
    NetworkFetcher() noexcept = default;
    ~NetworkFetcher() noexcept;

    NetworkFetcher(const NetworkFetcher&)            = delete;
    NetworkFetcher& operator=(const NetworkFetcher&) = delete;

    // Attach a global reference to a com.openflightp.HttpClient instance.
    // Pass nullptr or call detach() to clear.
    bool attach(JNIEnv* env, jobject client) noexcept;
    void detach() noexcept;
    bool isAttached() const noexcept { return clientRef_ != nullptr; }

    // Returns an empty TileBlob on failure (network error, size cap,
    // missing client, etc.).
    TileBlob fetch(const std::string& url) noexcept;

    // Returns the cached JavaVM* (set during attach). May return
    // null if no HttpClient is attached yet. Used by the async
    // tile-fetch worker to call AttachCurrentThread before
    // performing a JNI call from a non-Android-managed thread.
    JavaVM* getJavaVM() const noexcept { return jvm_; }

private:
    JavaVM* jvm_       = nullptr;
    jobject  clientRef_ = nullptr;   // global ref
    jclass   clientClass_ = nullptr; // global ref
    jmethodID fetchMethod_ = nullptr;
};

} // namespace aviation::storage
