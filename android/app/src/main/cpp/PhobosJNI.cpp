#include <algorithm>
#include <map>
#include <mutex>
#include <vector>
#include <jni.h>
#include <android/log.h>
#include <ares/ares.hpp>
#include <ares/psp/kernel/disc-info.hpp>
#include "PhobosRunner.hpp"

using namespace nall;
using namespace nall::primitives;

extern "C" JNIEXPORT jstring JNICALL
Java_com_phobos_emulator_PhobosCore_stringFromJNI(JNIEnv* env, jobject) {
    return env->NewStringUTF("Phobos Engine Ready");
}

static std::map<string, std::vector<string>> systemExtensions = {
    {"Atari 2600", {"a26", "bin"}},
    {"ColecoVision", {"col", "cv"}},
    {"Famicom", {"fc", "nes", "unf", "unif", "unh", "fds"}},
    {"Super Famicom", {"sfc", "smc", "swc", "fig", "bs", "st"}},
    {"Super Game Boy", {"gb"}},
    {"Arcade", {"zip"}},
    {"Mega LD", {"mmi"}},
    {"PC Engine LD", {"mmi"}},
    {"Nintendo 64", {"n64", "v64", "z64", "n64dd", "ndd", "d64"}},
    {"Game Boy", {"gb"}},
    {"Game Boy Color", {"gb", "gbc", "nbc"}},
    {"Game Boy Advance", {"gba"}},
    {"SG-1000", {"sg1000", "sg"}},
    {"Master System", {"ms", "sms"}},
    {"Mega Drive", {"md", "gen", "bin"}},
    {"Mega 32X", {"32x", "bin"}},
    {"Game Gear", {"gg"}},
    {"Mega CD", {"cue", "chd", "iso"}},
    {"Mega CD 32X", {"cue", "chd", "iso"}},
    {"PlayStation", {"cue", "chd", "exe", "ps-exe", "pbp", "iso", "mdf", "img"}},
    // No .prx: mostly modules beside an EBOOT.PBP, not programs.
    {"PlayStation Portable", {"iso", "cso", "zso", "dax", "jso", "chd", "pbp", "elf"}},
    {"Neo Geo", {"ng", "neo"}},
    {"Neo Geo CD", {"ngc", "cue", "chd", "iso", "bin", "zip"}},
    {"Neo Geo Pocket", {"ngp", "nap"}},
    {"Neo Geo Pocket Color", {"ngpc", "ngc", "nbc"}},
    {"ZX Spectrum", {"wav", "tzx", "tap"}},
    {"ZX Spectrum 128", {"wav", "tzx", "tap"}},
    {"PC Engine", {"pce", "tg16"}},
    {"PC Engine CD", {"cue", "chd"}},
    {"SuperGrafx", {"sgx"}},
    {"WonderSwan", {"ws"}},
    {"WonderSwan Color", {"wsc"}},
    {"Pocket Challenge V2", {"pc2", "pcv2"}},
    {"MSX", {"msx", "rom", "wav", "tzx", "tsx", "cas"}},
    {"MSX2", {"msx2", "rom", "wav", "tzx", "tsx", "cas"}},
};

extern "C" JNIEXPORT jobject JNICALL
Java_com_phobos_emulator_PhobosCore_enumerateSystems(JNIEnv* env, jobject) {
    jclass listClass = env->FindClass("java/util/ArrayList");
    jmethodID listConstructor = env->GetMethodID(listClass, "<init>", "()V");
    jmethodID listAdd = env->GetMethodID(listClass, "add", "(Ljava/lang/Object;)Z");
    jobject list = env->NewObject(listClass, listConstructor);

    for (const auto& pair : systemExtensions) {
        jstring s = env->NewStringUTF((const char*)pair.first);
        env->CallBooleanMethod(list, listAdd, s);
        env->DeleteLocalRef(s);
    }

    return list;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_loadRom(JNIEnv* env, jobject, jstring systemName, jstring uriString, jstring romName) {
    const char* nativeSystemName = env->GetStringUTFChars(systemName, 0);
    const char* nativeUriString = env->GetStringUTFChars(uriString, 0);
    const char* nativeRomName = romName ? env->GetStringUTFChars(romName, 0) : "";

    __android_log_print(ANDROID_LOG_INFO, "PhobosJNI", "loadRom: system=%s, uri=%s, rom=%s", nativeSystemName, nativeUriString, nativeRomName);

    bool success = ares::initialize(nativeSystemName, nativeUriString, nativeRomName);

    env->ReleaseStringUTFChars(systemName, nativeSystemName);
    env->ReleaseStringUTFChars(uriString, nativeUriString);
    if (nativeRomName[0]) env->ReleaseStringUTFChars(romName, nativeRomName);

    return success ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_phobos_emulator_PhobosCore_loadProblem(JNIEnv* env, jobject) {
    return env->NewStringUTF((const char*)ares::lastLoadProblem());
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_loadSecondaryRom(JNIEnv* env, jobject, jstring systemName, jstring uriString) {
    const char* nativeSystemName = env->GetStringUTFChars(systemName, 0);
    const char* nativeUriString = env->GetStringUTFChars(uriString, 0);

    __android_log_print(ANDROID_LOG_INFO, "PhobosJNI", "loadSecondaryRom: system=%s, uri=%s", nativeSystemName, nativeUriString);

    bool success = ares::loadSecondaryRom(nativeSystemName, nativeUriString);

    env->ReleaseStringUTFChars(systemName, nativeSystemName);
    env->ReleaseStringUTFChars(uriString, nativeUriString);

    return success ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_unloadSystem(JNIEnv* env, jobject) {
    ares::unloadSystem();
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPause(JNIEnv* env, jobject, jboolean paused) {
    ares::setPause(paused);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setFastForward(JNIEnv* env, jobject, jboolean enabled) {
    ares::setFastForward(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setFastForwardSpeed(JNIEnv* env, jobject, jfloat speed) {
    ares::setFastForwardSpeed((f32)speed);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setSlowMotion(JNIEnv* env, jobject, jfloat speed) {
    ares::setSlowMotion((f32)speed);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setNgcdLoadSpeed(JNIEnv* env, jobject, jint speed) {
    ares::setNgcdLoadSpeed((s32)speed);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setZxLoadSpeed(JNIEnv* env, jobject, jint speed) {
    ares::setZxLoadSpeed((s32)speed);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setMsxLoadSpeed(JNIEnv* env, jobject, jint speed) {
    ares::setMsxLoadSpeed((s32)speed);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setZxTapeAuto(JNIEnv* env, jobject, jboolean enabled) {
    ares::setZxTapeAuto(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64DebugLogging(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64DebugLogging(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_resetSystem(JNIEnv* env, jobject) {
    ares::resetSystem();
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_frameAdvance(JNIEnv* env, jobject) {
    ares::frameAdvance();
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_dumpNgGfx(JNIEnv* env, jobject, jstring dir) {
    const char* nativeDir = env->GetStringUTFChars(dir, 0);
    ares::dumpNgGfx(nativeDir);
    env->ReleaseStringUTFChars(dir, nativeDir);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setMuteAudio(JNIEnv* env, jobject, jboolean muted) {
    ares::setMuteAudio(muted);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_setShader(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    bool success = ares::setShader(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
    return success ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_saveState(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    bool success = ares::saveState(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
    return success ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_phobos_emulator_PhobosCore_trySaveState(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    int result = ares::trySaveState(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
    return result;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_loadState(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    bool success = ares::loadState(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
    return success ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_phobos_emulator_PhobosCore_getSaveFiles(JNIEnv* env, jobject) {
    auto files = ares::getSaveFiles();
    jobjectArray array = env->NewObjectArray((jsize)files.size(), env->FindClass("java/lang/String"), nullptr);
    for (jsize i = 0; i < (jsize)files.size(); i++) {
        jstring entry = env->NewStringUTF((const char*)files[i]);
        env->SetObjectArrayElement(array, i, entry);
        env->DeleteLocalRef(entry);
    }
    return array;
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_phobos_emulator_PhobosCore_getButtonNames(JNIEnv* env, jobject) {
    auto names = ares::getButtonNames();
    jobjectArray array = env->NewObjectArray((jsize)names.size(), env->FindClass("java/lang/String"), nullptr);
    for (jsize i = 0; i < (jsize)names.size(); i++) {
        jstring entry = env->NewStringUTF((const char*)names[i]);
        env->SetObjectArrayElement(array, i, entry);
        env->DeleteLocalRef(entry);
    }
    return array;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_flushSaves(JNIEnv*, jobject) {
    ares::flushSaves();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_takeScreenshot(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    if (!nativePath) {
        env->ExceptionClear();
        return JNI_FALSE;
    }
    bool success = ares::takeScreenshot(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
    return success ? JNI_TRUE : JNI_FALSE;
}

// The picture captureScreenshot took, kept for writeScreenshot: the app takes one screenshot at a time.
static std::mutex keptShotMutex;
static ares::ScreenshotPicture keptShot;

extern "C" JNIEXPORT jintArray JNICALL
Java_com_phobos_emulator_PhobosCore_captureScreenshot(JNIEnv* env, jobject, jint maxSize) {
    ares::ScreenshotPicture picture;
    if (!ares::captureScreenshot(picture)) return nullptr;
    // A copy to show, at most maxSize either way: each of its pixels the average of a square of the picture's.
    u32 longest = std::max(picture.width, picture.height);
    u32 limit = (u32)std::max<jint>(1, maxSize);
    u32 step = std::max<u32>(1, (longest + limit - 1) / limit);
    u32 width = std::max<u32>(1, picture.width / step);
    u32 height = std::max<u32>(1, picture.height / step);
    std::vector<jint> copy(2 + (size_t)width * height);
    copy[0] = (jint)width;
    copy[1] = (jint)height;
    u32 area = step * step;
    for (u32 y = 0; y < height && (y + 1) * step <= picture.height; y++) {
        for (u32 x = 0; x < width && (x + 1) * step <= picture.width; x++) {
            u32 r = 0, g = 0, b = 0;
            for (u32 dy = 0; dy < step; dy++) {
                const u32* line = picture.pixels.data() + (size_t)(y * step + dy) * picture.width + x * step;
                for (u32 dx = 0; dx < step; dx++) {
                    r += (line[dx] >> 16) & 0xFF;
                    g += (line[dx] >> 8) & 0xFF;
                    b += line[dx] & 0xFF;
                }
            }
            copy[2 + (size_t)y * width + x] = (jint)(0xFF000000u | ((r / area) << 16) | ((g / area) << 8) | (b / area));
        }
    }
    jintArray array = env->NewIntArray((jsize)copy.size());
    if (array) {
        env->SetIntArrayRegion(array, 0, (jsize)copy.size(), copy.data());
    } else {
        // No room for the copy: the picture's still written, shown as none ({0, 0}).
        env->ExceptionClear();
        array = env->NewIntArray(2);
        if (!array) {
            // Nor for that: no screenshot.
            env->ExceptionClear();
            return nullptr;
        }
    }
    std::lock_guard<std::mutex> lock(keptShotMutex);
    keptShot = std::move(picture);
    return array;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_writeScreenshot(JNIEnv* env, jobject, jstring path) {
    ares::ScreenshotPicture picture;
    {
        std::lock_guard<std::mutex> lock(keptShotMutex);
        picture = std::move(keptShot);
        keptShot = {};
    }
    if (picture.pixels.empty()) return JNI_FALSE;
    const char* nativePath = env->GetStringUTFChars(path, 0);
    if (!nativePath) {
        env->ExceptionClear();
        return JNI_FALSE;
    }
    bool written = ares::writeScreenshot(picture, nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
    return written ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_releaseScreenshot(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lock(keptShotMutex);
    keptShot = {};
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setFastBoot(JNIEnv* env, jobject, jboolean enabled) {
    ares::setFastBoot(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setSkipBootRom(JNIEnv* env, jobject, jboolean enabled) {
    ares::setSkipBootRom(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setRegion(JNIEnv* env, jobject, jint regionIndex) {
    ares::setRegion((s32)regionIndex);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64Upscale(JNIEnv* env, jobject, jint factor) {
    ares::setN64Upscale((s32)factor);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64Recompiler(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64Recompiler(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1Recompiler(JNIEnv* env, jobject, jboolean enabled) {
    ares::setPs1Recompiler(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1RunAhead(JNIEnv* env, jobject, jint frames) {
    ares::setPs1RunAhead((s32)frames);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1Renderer(JNIEnv* env, jobject, jstring renderer) {
    const char* nativeRenderer = renderer ? env->GetStringUTFChars(renderer, nullptr) : nullptr;
    ares::setPs1Renderer(nativeRenderer);
    if (renderer) env->ReleaseStringUTFChars(renderer, nativeRenderer);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1InternalResolution(JNIEnv* env, jobject, jint scale) {
    ares::setPs1InternalResolution((s32)scale);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1TextureFilter(JNIEnv* env, jobject, jint mode) {
    ares::setPs1TextureFilter((s32)mode);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1Anisotropy(JNIEnv* env, jobject, jint aniso) {
    ares::setPs1Anisotropy((s32)aniso);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setLogLevel(JNIEnv* env, jobject, jint level) {
    ares::setLogLevel((s32)level);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setCustomDriverPath(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setCustomDriverPath(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1AnalogMode(JNIEnv* env, jobject, jboolean enabled) {
    ares::setPs1AnalogMode(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1ControllerFeel(JNIEnv* env, jobject, jint sensitivityPercent, jint deadzonePercent, jboolean analogInDigitalMode) {
    ares::setPs1ControllerFeel((s32)sensitivityPercent, (s32)deadzonePercent, analogInDigitalMode == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1AnalogSensitivity(JNIEnv* env, jobject, jint sensitivityPercent) {
    ares::setPs1AnalogSensitivity((s32)sensitivityPercent);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1AnalogDeadzone(JNIEnv* env, jobject, jint deadzonePercent) {
    ares::setPs1AnalogDeadzone((s32)deadzonePercent);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPs1AnalogInDigitalMode(JNIEnv* env, jobject, jboolean enabled) {
    ares::setPs1AnalogInDigitalMode(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_phobos_emulator_PhobosCore_getDisplayPreferHighRefreshOverride(JNIEnv* env, jobject) {
    return (jint)ares::getDisplayPreferHighRefreshOverride();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_togglePs1AnalogMode(JNIEnv* env, jobject) {
    return ares::togglePs1AnalogMode() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setStickToDpad(JNIEnv* env, jobject, jboolean enabled) {
    ares::setStickToDpad(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setKeyboardKey(JNIEnv* env, jobject, jstring label, jboolean pressed) {
    const char* nativeLabel = label ? env->GetStringUTFChars(label, nullptr) : nullptr;
    if (nativeLabel) {
        ares::setKeyboardKey(nativeLabel, pressed == JNI_TRUE);
        env->ReleaseStringUTFChars(label, nativeLabel);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_clearOnScreenKeys(JNIEnv* env, jobject) {
    ares::clearOnScreenKeys();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_playTape(JNIEnv* env, jobject) {
    return ares::playTape() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setZxControlScheme(JNIEnv* env, jobject, jint scheme) {
    ares::setZxControlScheme(scheme);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setZxStickToKeys(JNIEnv* env, jobject, jboolean enabled) {
    ares::setZxStickToKeys(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setZxReversePitch(JNIEnv* env, jobject, jboolean enabled) {
    ares::setZxReversePitch(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setZxKeyBinding(JNIEnv* env, jobject, jstring label, jint bit) {
    const char* cstr = env->GetStringUTFChars(label, nullptr);
    if (cstr) {
        ares::setZxKeyBinding(cstr, bit);
        env->ReleaseStringUTFChars(label, cstr);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setZxTapeMuted(JNIEnv* env, jobject, jboolean muted) {
    ares::setZxTapeMuted(muted);
}

extern "C" JNIEXPORT jintArray JNICALL
Java_com_phobos_emulator_PhobosCore_getZxTapeState(JNIEnv* env, jobject) {
    auto state = ares::getZxTapeState();
    jintArray result = env->NewIntArray((jsize)state.size());
    if (result) env->SetIntArrayRegion(result, 0, (jsize)state.size(), state.data());
    return result;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setZxTapePlaying(JNIEnv* env, jobject, jboolean play) {
    ares::setZxTapePlaying(play == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_rewindZxTape(JNIEnv* env, jobject) {
    ares::rewindZxTape();
}

extern "C" JNIEXPORT jintArray JNICALL
Java_com_phobos_emulator_PhobosCore_getMsxTapeState(JNIEnv* env, jobject) {
    auto state = ares::getMsxTapeState();
    jintArray result = env->NewIntArray((jsize)state.size());
    if (result) env->SetIntArrayRegion(result, 0, (jsize)state.size(), state.data());
    return result;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_rewindMsxTape(JNIEnv* env, jobject) {
    ares::rewindMsxTape();
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setMsxTape(JNIEnv* env, jobject, jboolean data) {
    ares::setMsxTape(data);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setMsxTapeRecord(JNIEnv* env, jobject, jboolean armed) {
    ares::setMsxTapeRecord(armed);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64ExpansionPak(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64ExpansionPak(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64DisableVIProcessing(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64DisableVIProcessing(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64WeaveDeinterlacing(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64WeaveDeinterlacing(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64SupersampleScanout(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64SupersampleScanout(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64ViOverclock(JNIEnv* env, jobject, jint percent) {
    ares::setN64ViOverclock((s32)percent);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64CountPerOp(JNIEnv* env, jobject, jint value) {
    ares::setN64CountPerOp((s32)value);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64CpuOverclock(JNIEnv* env, jobject, jint factor) {
    ares::setN64CpuOverclock((s32)factor);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64AsyncRdp(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64AsyncRdp(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64ClampScissorToVi(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64ClampScissorToVi(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64FasterSync(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64FasterSync(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64SkipCaches(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64SkipCaches(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64RspTaskMode(JNIEnv* env, jobject, jboolean enabled) {
    ares::setN64RspTaskMode(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64RspOverclock(JNIEnv* env, jobject, jint factor) {
    ares::setN64RspOverclock((s32)factor);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPinFastestCore(JNIEnv* env, jobject, jboolean enabled) {
    ares::setPinFastestCore(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setBusyWaitPacing(JNIEnv* env, jobject, jboolean enabled) {
    ares::setBusyWaitPacing(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setVideoSettings(JNIEnv* env, jobject, jboolean overscan, jboolean colorEmulation, jboolean interframeBlending) {
    ares::setVideoSettings(overscan == JNI_TRUE, colorEmulation == JNI_TRUE, interframeBlending == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPixelAccuracy(JNIEnv* env, jobject, jboolean enabled) {
    ares::setPixelAccuracy(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setN64Pak(JNIEnv* env, jobject, jstring pakName) {
    const char* nativePakName = env->GetStringUTFChars(pakName, 0);
    ares::setN64Pak(nativePakName);
    env->ReleaseStringUTFChars(pakName, nativePakName);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_phobos_emulator_PhobosCore_getActiveN64Pak(JNIEnv* env, jobject) {
    return env->NewStringUTF(ares::getActiveN64Pak());
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_getRumbleState(JNIEnv* env, jobject) {
    return ares::getRumbleState() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_phobos_emulator_PhobosCore_getRumbleMotors(JNIEnv* env, jobject) {
    return (jint)ares::getRumbleMotors();
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setRomFd(JNIEnv* env, jobject, jint fd) {
    ares::setRomFd((s32)fd);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setSecondaryRomFd(JNIEnv* env, jobject, jint fd) {
    ares::setSecondaryRomFd((s32)fd);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setRomPath(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setRomPath(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setSecondaryRomPath(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setSecondaryRomPath(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setSurface(JNIEnv* env, jobject, jobject surface, jint generation) {
    ares::setSurface(env, surface, generation);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setEmulationRunning(JNIEnv* env, jobject, jboolean running) {
    ares::setEmulationRunning(running);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_isFirstFrameRendered(JNIEnv* env, jobject) {
    return ares::isFirstFrameRendered() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_phobos_emulator_PhobosCore_getBlacklistedPipelineCount(JNIEnv* env, jobject) {
    // Pipeline failure count is reported as part of getPerformanceStats(),
    // which has access to the N64 headers via PhobosRunner.cpp.
    return 0;
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_phobos_emulator_PhobosCore_getNewLogs(JNIEnv* env, jobject) {
    std::vector<ares::LogEntry> logs = ares::getNewLogs();

    jclass listClass = env->FindClass("java/util/ArrayList");
    jmethodID listConstructor = env->GetMethodID(listClass, "<init>", "()V");
    jmethodID listAdd = env->GetMethodID(listClass, "add", "(Ljava/lang/Object;)Z");
    jobject list = env->NewObject(listClass, listConstructor);

    jclass entryClass = env->FindClass("com/phobos/emulator/LogEntry");
    jmethodID entryConstructor = env->GetMethodID(entryClass, "<init>", "(ILjava/lang/String;)V");

    for (const auto& entry : logs) {
        jstring s = env->NewStringUTF((const char*)entry.message);
        jobject jEntry = env->NewObject(entryClass, entryConstructor, (s32)entry.level, s);
        env->CallBooleanMethod(list, listAdd, jEntry);
        env->DeleteLocalRef(s);
        env->DeleteLocalRef(jEntry);
    }

    return list;
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_phobos_emulator_PhobosCore_getSystemExtensions(JNIEnv* env, jobject, jstring systemName) {
    const char* nativeSystemName = env->GetStringUTFChars(systemName, 0);
    std::vector<string> extensions;
    auto it = systemExtensions.find(nativeSystemName);
    if (it != systemExtensions.end()) {
        extensions = it->second;
    }
    env->ReleaseStringUTFChars(systemName, nativeSystemName);

    jclass listClass = env->FindClass("java/util/ArrayList");
    jmethodID listConstructor = env->GetMethodID(listClass, "<init>", "()V");
    jmethodID listAdd = env->GetMethodID(listClass, "add", "(Ljava/lang/Object;)Z");
    jobject list = env->NewObject(listClass, listConstructor);

    for (const auto& ext : extensions) {
        jstring s = env->NewStringUTF((const char*)ext);
        env->CallBooleanMethod(list, listAdd, s);
        env->DeleteLocalRef(s);
    }

    return list;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setTempFilePath(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setTempFilePath(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setLoadDiskImageToRam(JNIEnv* env, jobject, jboolean enabled) {
    ares::setLoadDiskImageToRam(enabled);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setOrientationMode(JNIEnv* env, jobject, jboolean vertical) {
    ares::setOrientationMode(vertical);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setHomePath(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setHomePath(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setSavesPath(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setSavesPath(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPspMemoryStickPath(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setPspMemoryStickPath(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPspFontsPath(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setPspFontsPath(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPspDrawingThreads(JNIEnv* env, jobject, jint threads) {
    ares::setPspDrawingThreads((s32)threads);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPspRenderer(JNIEnv* env, jobject, jint renderer) {
    ares::setPspRenderer((s32)renderer);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPspResolution(JNIEnv* env, jobject, jint scale) {
    ares::setPspResolution((s32)scale);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPspGraphicsOverlap(JNIEnv* env, jobject, jint mode) {
    ares::setPspGraphicsOverlap((s32)mode);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPspThreadPlacement(JNIEnv* env, jobject, jboolean enabled) {
    ares::setPspThreadPlacement(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPspGeTiming(JNIEnv* env, jobject, jboolean psp) {
    ares::setPspGeTiming(psp != JNI_FALSE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPspFastFileIo(JNIEnv* env, jobject, jboolean fast) {
    ares::setPspFastFileIo(fast != JNI_FALSE);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_phobos_emulator_PhobosCore_takePspNotice(JNIEnv* env, jobject) {
    return env->NewStringUTF(ares::takePspNotice().c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_phobos_emulator_PhobosCore_takePs1Notice(JNIEnv* env, jobject) {
    return env->NewStringUTF(ares::takePs1Notice().c_str());
}

extern "C" JNIEXPORT jint JNICALL
Java_com_phobos_emulator_PhobosCore_pspDialogId(JNIEnv* env, jobject) {
    return (jint)ares::pspDialogId();
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_phobos_emulator_PhobosCore_pspDialog(JNIEnv* env, jobject) {
    auto bytes = ares::pspDialog();
    if (bytes.empty()) return nullptr;
    jbyteArray result = env->NewByteArray((jsize)bytes.size());
    if (result) env->SetByteArrayRegion(result, 0, (jsize)bytes.size(), (const jbyte*)bytes.data());
    return result;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_answerPspDialog(JNIEnv* env, jobject, jbyteArray answer) {
    if (!answer) return JNI_FALSE;
    std::vector<u8> bytes(env->GetArrayLength(answer));
    if (!bytes.empty()) env->GetByteArrayRegion(answer, 0, (jsize)bytes.size(), (jbyte*)bytes.data());
    return ares::answerPspDialog(bytes) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setPictureMultiple(JNIEnv* env, jobject, jint multiple) {
    ares::setPictureMultiple((s32)multiple);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setMemoryCardKey(JNIEnv* env, jobject, jstring key) {
    const char* nativeKey = env->GetStringUTFChars(key, 0);
    ares::setMemoryCardKey(nativeKey);
    env->ReleaseStringUTFChars(key, nativeKey);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setVulkanCachePath(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setVulkanCachePath(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setNativeLibraryDir(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setNativeLibraryDir(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setFirmwarePath(JNIEnv* env, jobject, jstring path) {
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::setFirmwarePath(nativePath);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_mapFirmwareFile(JNIEnv* env, jobject, jstring name, jstring path) {
    const char* nativeName = env->GetStringUTFChars(name, 0);
    const char* nativePath = env->GetStringUTFChars(path, 0);
    ares::mapFirmwareFile(nativeName, nativePath);
    env->ReleaseStringUTFChars(name, nativeName);
    env->ReleaseStringUTFChars(path, nativePath);
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_phobos_emulator_PhobosCore_missingFirmware(JNIEnv* env, jobject, jstring systemName) {
    const char* nativeSystemName = env->GetStringUTFChars(systemName, 0);
    auto missing = ares::missingFirmware(nativeSystemName);
    env->ReleaseStringUTFChars(systemName, nativeSystemName);

    jclass listClass = env->FindClass("java/util/ArrayList");
    jmethodID listConstructor = env->GetMethodID(listClass, "<init>", "()V");
    jmethodID listAdd = env->GetMethodID(listClass, "add", "(Ljava/lang/Object;)Z");
    jobject list = env->NewObject(listClass, listConstructor);
    for (const auto& key : missing) {
        jstring s = env->NewStringUTF((const char*)key);
        env->CallBooleanMethod(list, listAdd, s);
        env->DeleteLocalRef(s);
    }
    return list;
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_phobos_emulator_PhobosCore_getLaserdiscSides(JNIEnv* env, jobject) {
    auto sides = ares::laserdiscSides();
    jclass listClass = env->FindClass("java/util/ArrayList");
    jmethodID listConstructor = env->GetMethodID(listClass, "<init>", "()V");
    jmethodID listAdd = env->GetMethodID(listClass, "add", "(Ljava/lang/Object;)Z");
    jobject list = env->NewObject(listClass, listConstructor);
    for (const auto& side : sides) {
        jstring s = env->NewStringUTF((const char*)side);
        env->CallBooleanMethod(list, listAdd, s);
        env->DeleteLocalRef(s);
    }
    return list;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_setLaserdiscSide(JNIEnv* env, jobject, jstring side) {
    const char* nativeSide = env->GetStringUTFChars(side, 0);
    bool changed = ares::setLaserdiscSide(nativeSide);
    env->ReleaseStringUTFChars(side, nativeSide);
    return changed;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setInput(JNIEnv* env, jobject, jfloat lx, jfloat ly, jfloat rx, jfloat ry, jint buttons) {
    ares::setInput((f32)lx, (f32)ly, (f32)rx, (f32)ry, (s32)buttons);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phobos_emulator_PhobosCore_setInputWithEventTime(JNIEnv* env, jobject, jfloat lx, jfloat ly, jfloat rx, jfloat ry,
                                                          jint buttons, jlong eventTimeMs) {
    ares::setInputWithEventTime((f32)lx, (f32)ly, (f32)rx, (f32)ry, (s32)buttons, (s64)eventTimeMs);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phobos_emulator_PhobosCore_ps1InputLatencyEnabled(JNIEnv* env, jobject) {
    return ares::ps1InputLatencyEnabled() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_phobos_emulator_PhobosCore_getPerformanceStats(JNIEnv* env, jobject) {
    ares::PerformanceStats stats = ares::getPerformanceStats();

    jclass cls = env->FindClass("com/phobos/emulator/PerformanceStats");
    jmethodID constructor = env->GetMethodID(cls, "<init>", "(DDIIZIDJII)V");

    return env->NewObject(cls, constructor, (f64)stats.fps, (f64)stats.frameTime, (s32)stats.activeCore,
                          (s32)stats.pipelineFailures, (jboolean)stats.isAdrenoDriver,
                          (s32)stats.emuTid, (f64)stats.targetFps, (jlong)stats.playTimeMs,
                          (jint)stats.renderWidth, (jint)stats.renderHeight);
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_phobos_emulator_PhobosCore_getFrameTimes(JNIEnv* env, jobject) {
    f32 values[240];
    u32 count = ares::getFrameTimes(values, 240);
    jfloatArray result = env->NewFloatArray((jsize)count);
    if (result && count) env->SetFloatArrayRegion(result, 0, (jsize)count, values);
    return result;
}

extern "C" JNIEXPORT jdouble JNICALL
Java_com_phobos_emulator_PhobosCore_getRefreshRateHint(JNIEnv*, jobject) {
    return (jdouble)ares::getRefreshRateHint();
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_phobos_emulator_PhobosCore_getVideoGeometry(JNIEnv* env, jobject) {
    ares::VideoGeometry geometry = ares::getVideoGeometry();
    jfloat values[2] = {(jfloat)geometry.width, (jfloat)geometry.height};
    jfloatArray result = env->NewFloatArray(2);
    if (result) env->SetFloatArrayRegion(result, 0, 2, values);
    return result;
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_phobos_emulator_PhobosCore_pspDiscInfo(JNIEnv* env, jobject, jint fd) {
    auto file = vfs::descriptor::open((int)fd);
    if(!file) return nullptr;
    auto read = [file](u64 offset, void* data, u64 size) -> u64 {
        if(offset >= file->size()) return 0;
        size = std::min<u64>(size, file->size() - offset);
        if(auto bytes = file->data()) memcpy(data, bytes + offset, size);
        else { file->seek(offset); file->read({(u8*)data, size}); }
        return size;
    };
    std::string problem;
    auto info = ares::PlayStationPortable::readDiscInfo(read, file->size(), problem);
    if(info.title.empty() && info.discId.empty()) return nullptr;
    jclass cls = env->FindClass("com/phobos/emulator/PspDiscInfo");
    jmethodID constructor = env->GetMethodID(cls, "<init>", "([BLjava/lang/String;Ljava/lang/String;[B)V");
    jbyteArray jTitle = env->NewByteArray((jsize)info.title.size());
    if(!info.title.empty()) env->SetByteArrayRegion(jTitle, 0, (jsize)info.title.size(), (const jbyte*)info.title.data());
    jstring jDiscId = env->NewStringUTF(info.discId.c_str());
    jstring jRegion = env->NewStringUTF(info.region.c_str());
    jbyteArray jIcon = env->NewByteArray((jsize)info.icon.size());
    if(!info.icon.empty()) env->SetByteArrayRegion(jIcon, 0, (jsize)info.icon.size(), (const jbyte*)info.icon.data());
    return env->NewObject(cls, constructor, jTitle, jDiscId, jRegion, jIcon);
}
