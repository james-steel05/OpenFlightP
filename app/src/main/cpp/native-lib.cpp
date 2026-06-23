// native-lib.cpp — JNI handshake layer (M1 / Step 1)
//
// Satisfies: project_plan_scope.md §3 (Java Native Interface bridge)
//            build_plan.md §3 Step 1 (Environment Handshake Verification)
//            requirements_spec.md §3.2 (Requirements Traceability — file tag)
//
// M1 wires up only the JNI handshake that the Kotlin/Java wrapper uses
// to confirm the C++ toolchain produced a loadable shared object. The
// concrete tile provider, parser, and renderer entry points are
// registered in later milestones (M2+).

#include <jni.h>
#include <android/log.h>
#include <string>

#include "core/Engine.hpp"

namespace {

// Android log tag for native-side diagnostics.
constexpr const char* kLogTag = "AviationEngineJNI";

// Bridge the aviation::core C++ façade to the Java side. We pass the
// UTF-8 string into a jstring using the standard JNI helper; the JVM
// owns the resulting reference.
jstring makeJString(JNIEnv* env, const std::string& value) noexcept {
    return env->NewStringUTF(value.c_str());
}

} // namespace

extern "C" {

// JNI handshake: returns the engine version + M1 marker string to the
// Kotlin/Java wrapper so it can verify that the C++ core compiled,
// linked, and loaded successfully.
//
// Java signature:
//   public static native String nativeHandshake();
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeHandshake(JNIEnv* env, jclass /* clazz */) {
    const std::string handshake = aviation::core::Engine::handshakeString();

    __android_log_print(
            ANDROID_LOG_INFO,
            kLogTag,
            "JNI handshake invoked: %s",
            handshake.c_str());

    return makeJString(env, handshake);
}

} // extern "C"
