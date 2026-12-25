#include "Runtime.h"
#include <jni.h>
#include <android/log.h>
#include <cstring>

namespace infinite {
bool bindEditionJni(JavaVM* vm, JNIEnv* env);
}

namespace {

infinite::Runtime runtime;
jclass platformClass = nullptr;
jmethodID chestCall = nullptr;
jmethodID activateScreen = nullptr;
jmethodID readAsset = nullptr;
jmethodID readLanguageFiles = nullptr;
jmethodID saveSettings = nullptr;
jclass byteBufferClass = nullptr;
jmethodID allocateDirect = nullptr;

void checkJava(JNIEnv* env, const char* code, const char* message) {
    if (!env->ExceptionCheck()) return;
    env->ExceptionClear();
    throw infinite::Error(code, message);
}

struct DeleteReference {
    JNIEnv* env;
    void operator()(jobject ref) const { env->DeleteLocalRef(ref); }
};
template <typename T>
using Reference = std::unique_ptr<std::remove_pointer_t<T>, DeleteReference>;
JavaVM* javaVm = nullptr;
jclass audioClass = nullptr;
jmethodID audioConstructor = nullptr;
jmethodID audioCall = nullptr;
jmethodID audioClose = nullptr;

std::string utf8(JNIEnv* env, jstring value) {
    if (!value) throw infinite::Error("invalid_argument", "JNI 字符串为空");
    auto release = [env, value](const jchar* chars) { env->ReleaseStringChars(value, chars); };
    std::unique_ptr<const jchar, decltype(release)> borrowed(env->GetStringChars(value, nullptr), release);
    if (!borrowed) throw std::bad_alloc();
    const jchar* const chars = borrowed.get();
    std::string result;
    const jsize length = env->GetStringLength(value);
    for (jsize index = 0; index < length; ++index) {
        uint32_t code = chars[index];
        if (code >= 0xd800 && code <= 0xdbff && index + 1 < length && chars[index + 1] >= 0xdc00 && chars[index + 1] <= 0xdfff) {
            code = 0x10000 + ((code - 0xd800) << 10) + (chars[++index] - 0xdc00);
        } else if (code >= 0xd800 && code <= 0xdfff) code = 0xfffd;
        if (code < 0x80) result.push_back(static_cast<char>(code));
        else if (code < 0x800) {
            result.push_back(static_cast<char>(0xc0 | (code >> 6)));
            result.push_back(static_cast<char>(0x80 | (code & 0x3f)));
        } else if (code < 0x10000) {
            result.push_back(static_cast<char>(0xe0 | (code >> 12)));
            result.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
            result.push_back(static_cast<char>(0x80 | (code & 0x3f)));
        } else {
            result.push_back(static_cast<char>(0xf0 | (code >> 18)));
            result.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3f)));
            result.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
            result.push_back(static_cast<char>(0x80 | (code & 0x3f)));
        }
    }
    return result;
}

jstring javaString(JNIEnv* env, const std::string& text) {
    // JSON escapes non-BMP data only when needed. Decode UTF-8 through Java's standard charset.
    const Reference<jbyteArray> bytes(env->NewByteArray(static_cast<jsize>(text.size())), {env});
    if (!bytes) return nullptr;
    env->SetByteArrayRegion(bytes.get(), 0, static_cast<jsize>(text.size()), reinterpret_cast<const jbyte*>(text.data()));
    if (env->ExceptionCheck()) return nullptr;
    const Reference<jclass> stringClass(env->FindClass("java/lang/String"), {env});
    if (!stringClass) return nullptr;
    const jmethodID constructor = env->GetMethodID(stringClass.get(), "<init>", "([BLjava/lang/String;)V");
    if (!constructor) return nullptr;
    const Reference<jstring> charset(env->NewStringUTF("UTF-8"), {env});
    if (!charset) return nullptr;
    return static_cast<jstring>(env->NewObject(stringClass.get(), constructor, bytes.get(), charset.get()));
}

// Android callbacks already have an environment. A QuickJS worker can also own one for audio.
class ThreadEnv {
public:
    ThreadEnv() {
        const jint status = javaVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (status == JNI_OK) return;
        if (status != JNI_EDETACHED) throw infinite::Error("jni_env", "读取 Android 环境失败");
        if (javaVm->AttachCurrentThread(&env, nullptr) != JNI_OK)
            throw infinite::Error("jni_env", "工作线程连接 Android 失败");
        attached = true;
    }

    ~ThreadEnv() {
        if (attached) javaVm->DetachCurrentThread();
    }

    ThreadEnv(const ThreadEnv&) = delete;
    ThreadEnv& operator=(const ThreadEnv&) = delete;
    JNIEnv* env = nullptr;
private:
    bool attached = false;
};

class AudioSession {
public:
    AudioSession() {
        player = env->NewObject(audioClass, audioConstructor);
        if (!player) {
            env->ExceptionClear();
            throw infinite::Error("script_audio", "脚本音频初始化失败");
        }
    }

    ~AudioSession() {
        env->CallVoidMethod(player, audioClose);
        if (env->ExceptionCheck()) {
            env->ExceptionDescribe();
            env->ExceptionClear();
            __android_log_write(ANDROID_LOG_ERROR, "InfiniteTexture", "Android 音频关闭失败");
        }
        env->DeleteLocalRef(player);
    }

    infinite::script::Value call(const infinite::script::Value& command, std::string_view bytes) {
        constexpr jint localReferences = 8;
        if (env->PushLocalFrame(localReferences) < 0) {
            env->ExceptionClear();
            throw std::bad_alloc();
        }
        const auto pop = [](JNIEnv* current) { current->PopLocalFrame(nullptr); };
        const std::unique_ptr<JNIEnv, decltype(pop)> frame(env, pop);
        jstring input = javaString(env, command.dump());
        checkJava();
        jbyteArray payload = nullptr;
        if (!bytes.empty()) {
            const jsize length = static_cast<jsize>(bytes.size());
            payload = env->NewByteArray(length);
            checkJava();
            env->SetByteArrayRegion(payload, 0, length, reinterpret_cast<const jbyte*>(bytes.data()));
            checkJava();
        }
        jstring response = static_cast<jstring>(env->CallObjectMethod(player, audioCall, input, payload));
        checkJava();
        infinite::script::Value reply = infinite::script::Value::parse(utf8(env, response));
        if (reply.contains("error")) throw infinite::Error("script_audio", reply.at("error").string());
        return reply.at("value");
    }
private:
    void checkJava() {
        if (!env->ExceptionCheck()) return;
        env->ExceptionClear();
        throw infinite::Error("script_audio", "Android 音频桥接失败");
    }
    ThreadEnv thread;
    JNIEnv* const env = thread.env;
    jobject player = nullptr;
};

jstring errorResponse(JNIEnv* env, const char* code, const char* message) noexcept {
    if (env->ExceptionCheck()) env->ExceptionClear();
    try {
        return javaString(env, infinite::failure(code, message));
    } catch (...) {
        return env->NewStringUTF(R"({"v":1,"ok":false,"error":{"code":"native_error","message":"JNI error"}})");
    }
}

template <typename Operation>
jstring boundary(JNIEnv* env, Operation operation) noexcept {
    try {
        return javaString(env, infinite::success(operation()));
    } catch (const infinite::Error& error) {
        return errorResponse(env, error.code.c_str(), error.what());
    } catch (const std::exception& error) {
        return errorResponse(env, "native_error", error.what());
    } catch (...) {
        return errorResponse(env, "native_error", "未识别的 C++ 异常");
    }
}

jstring init(JNIEnv* env, jclass, jstring config) {
    return boundary(env, [&] { return runtime.init(infinite::parse(utf8(env, config)).get()); });
}

jstring query(JNIEnv* env, jclass, jstring id, jstring what) {
    return boundary(env, [&] { return runtime.query(utf8(env, id), utf8(env, what)); });
}

jstring action(JNIEnv* env, jclass, jstring id, jstring name, jstring args) {
    return boundary(env, [&] {
        std::string serialized = utf8(env, args);
        infinite::crypto::Wipe serializedWipe(serialized);
        const infinite::Json arguments = infinite::sensitive(infinite::parse(serialized));
        return runtime.action(utf8(env, id), utf8(env, name), arguments.get());
    });
}

jstring actionBinary(JNIEnv* env, jclass, jstring id, jstring operation, jstring args,
                     jobject input, jobjectArray output) {
    return boundary(env, [&] {
        if (!input || !output || env->GetArrayLength(output) != 1)
            throw infinite::Error("invalid_argument", "缺少 JNI 二进制输入或输出");
        const jlong size = env->GetDirectBufferCapacity(input);
        const void* address = env->GetDirectBufferAddress(input);
        if (size < 0 || (size > 0 && !address))
            throw infinite::Error("invalid_argument", "JNI 二进制输入必须是直接 ByteBuffer");
        const infinite::Json arguments = infinite::parse(utf8(env, args));
        const std::span bytes(static_cast<const uint8_t*>(address), static_cast<size_t>(size));
        std::string content;
        infinite::Json result = runtime.action(utf8(env, id), utf8(env, operation), arguments.get(), {bytes, &content});
        if (content.size() > static_cast<size_t>(INT32_MAX))
            throw infinite::Error("jni_buffer", "JNI 输出超过直接缓冲区长度范围");
        const Reference<jobject> buffer(
            env->CallStaticObjectMethod(byteBufferClass, allocateDirect, static_cast<jint>(content.size())), {env});
        checkJava(env, "jni_buffer", "无法分配 JNI 输出缓冲区");
        if (!buffer) throw infinite::Error("jni_buffer", "无法分配 JNI 输出缓冲区");
        void* destination = env->GetDirectBufferAddress(buffer.get());
        if (!content.empty() && !destination) throw infinite::Error("jni_buffer", "JNI 输出缓冲区不是直接缓冲区");
        if (!content.empty()) std::memcpy(destination, content.data(), content.size());
        env->SetObjectArrayElement(output, 0, buffer.get());
        checkJava(env, "jni_buffer", "无法发布 JNI 输出缓冲区");
        return result;
    });
}

const JNINativeMethod methods[] = {
    {const_cast<char*>("init"), const_cast<char*>("(Ljava/lang/String;)Ljava/lang/String;"), reinterpret_cast<void*>(init)},
    {const_cast<char*>("query"), const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"), reinterpret_cast<void*>(query)},
    {const_cast<char*>("action"), const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"), reinterpret_cast<void*>(action)},
    {const_cast<char*>("actionBinary"), const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/nio/ByteBuffer;[Ljava/nio/ByteBuffer;)Ljava/lang/String;"), reinterpret_cast<void*>(actionBinary)},
};

}

namespace infinite {

std::string readModuleAsset(const char* name) {
    ThreadEnv thread;
    JNIEnv* env = thread.env;
    const Reference<jstring> key(env->NewStringUTF(name), {env});
    if (!key) throw std::bad_alloc();
    const Reference<jbyteArray> bytes(static_cast<jbyteArray>(
        env->CallStaticObjectMethod(platformClass, readAsset, key.get())), {env});
    checkJava(env, "asset_read", name);
    std::string result(static_cast<size_t>(env->GetArrayLength(bytes.get())), '\0');
    env->GetByteArrayRegion(bytes.get(), 0, static_cast<jsize>(result.size()), reinterpret_cast<jbyte*>(result.data()));
    checkJava(env, "asset_read", name);
    return result;
}

std::string itemLanguageFiles() {
    ThreadEnv thread;
    JNIEnv* env = thread.env;
    const Reference<jstring> value(static_cast<jstring>(env->CallStaticObjectMethod(platformClass, readLanguageFiles)), {env});
    checkJava(env, "asset_read", "读取游戏语言文件失败");
    return utf8(env, value.get());
}

void saveFeatureSettings(const char* id, const cJSON& settings) {
    ThreadEnv thread;
    JNIEnv* env = thread.env;
    const Reference<jstring> key(env->NewStringUTF(id), {env});
    if (!key) throw std::bad_alloc();
    const Reference<jstring> value(javaString(env, encode(&settings)), {env});
    checkJava(env, "settings_failed", "无法编码功能偏好");
    if (!value) throw std::bad_alloc();
    env->CallStaticVoidMethod(platformClass, saveSettings, key.get(), value.get());
    checkJava(env, "settings_failed", "无法保存功能偏好");
}

}

infinite::Json infinite::chestStorage(const cJSON& command) {
    ThreadEnv thread;
    JNIEnv* env = thread.env;
    const Reference<jstring> input(javaString(env, encode(&command)), {env});
    if (!input) throw std::bad_alloc();
    const Reference<jstring> output(
        static_cast<jstring>(env->CallStaticObjectMethod(platformClass, chestCall, input.get())), {env});
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        throw Error("chest_storage", "箱子记忆存储操作失败");
    }
    return parse(utf8(env, output.get()));
}

void infinite::script::activateScriptLabels() {
    ThreadEnv thread;
    JNIEnv* env = thread.env;
    const jboolean active = env->CallStaticBooleanMethod(platformClass, activateScreen);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        throw Error("script_screen", "脚本绘图通知失败");
    }
    if (!active) throw Error("activity_unavailable", "activity_unavailable");
}

infinite::script::Playback infinite::script::openPlayback() {
    return [audio = std::make_shared<AudioSession>()](const Value& args, std::string_view data) {
        return audio->call(args, data);
    };
}

jint infiniteJniOnLoad(JavaVM* vm) {
    void* unused = nullptr; (void)unused;
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    javaVm = vm;
    jclass audio = env->FindClass("com/vdl/kong520/bridge/ScriptAudio");
    if (!audio) return JNI_ERR;
    audioClass = static_cast<jclass>(env->NewGlobalRef(audio));
    env->DeleteLocalRef(audio);
    if (!audioClass) return JNI_ERR;
    audioConstructor = env->GetMethodID(audioClass, "<init>", "()V");
    if (!audioConstructor) return JNI_ERR;
    audioCall = env->GetMethodID(audioClass, "call", "(Ljava/lang/String;[B)Ljava/lang/String;");
    if (!audioCall) return JNI_ERR;
    audioClose = env->GetMethodID(audioClass, "close", "()V");
    if (!audioClose) return JNI_ERR;
    const Reference<jclass> platform(env->FindClass("com/vdl/kong520/bridge/NativePlatform"), {env});
    if (!platform) return JNI_ERR;
    platformClass = static_cast<jclass>(env->NewGlobalRef(platform.get()));
    if (!platformClass) return JNI_ERR;
    chestCall = env->GetStaticMethodID(platformClass, "chestStorage", "(Ljava/lang/String;)Ljava/lang/String;");
    if (!chestCall) return JNI_ERR;
    activateScreen = env->GetStaticMethodID(platformClass, "activateScriptLabels", "()Z");
    if (!activateScreen) return JNI_ERR;
    readAsset = env->GetStaticMethodID(platformClass, "readAsset", "(Ljava/lang/String;)[B");
    if (!readAsset) return JNI_ERR;
    readLanguageFiles = env->GetStaticMethodID(platformClass, "itemLanguageFiles", "()Ljava/lang/String;");
    if (!readLanguageFiles) return JNI_ERR;
    saveSettings = env->GetStaticMethodID(platformClass, "saveFeatureSettings", "(Ljava/lang/String;Ljava/lang/String;)V");
    if (!saveSettings) return JNI_ERR;
    const Reference<jclass> byteBuffer(env->FindClass("java/nio/ByteBuffer"), {env});
    if (!byteBuffer) return JNI_ERR;
    byteBufferClass = static_cast<jclass>(env->NewGlobalRef(byteBuffer.get()));
    if (!byteBufferClass) return JNI_ERR;
    allocateDirect = env->GetStaticMethodID(byteBufferClass, "allocateDirect", "(I)Ljava/nio/ByteBuffer;");
    if (!allocateDirect) return JNI_ERR;
    if (!infinite::bindEditionJni(vm, env)) return JNI_ERR;
    const Reference<jclass> target(env->FindClass("com/vdl/kong520/bridge/Native"), {env});
    if (!target) return JNI_ERR;
    const jint result = env->RegisterNatives(target.get(), methods, sizeof(methods) / sizeof(methods[0]));
    return result == JNI_OK ? JNI_VERSION_1_6 : JNI_ERR;
}
