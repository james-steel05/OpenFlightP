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

private:
    JavaVM* jvm_       = nullptr;
    jobject  clientRef_ = nullptr;   // global ref
    jclass   clientClass_ = nullptr; // global ref
    jmethodID fetchMethod_ = nullptr;
};

} // namespace aviation::storage
