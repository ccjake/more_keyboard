import java.net.URI
import java.security.MessageDigest

plugins {
    id("com.android.application")
}

// Speech recognition (Apache-2.0). Not on Maven, so it is fetched once and checked.
val sherpa = file("libs/sherpa-onnx-2.0.4.aar")
if (!sherpa.exists()) {
    val url = "https://github.com/k2-fsa/sherpa-onnx/releases/download/v2.0.4/" +
        "sherpa-onnx-static-link-onnxruntime-2.0.4.aar"
    val bytes = URI(url).toURL().openStream().use { it.readBytes() }
    val hash = MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }
    check(hash == "0a8a733aeec4da28f0a22375606ee1c7d8b9c7125babd707a9a0d4e3a3975087") { "sherpa-onnx: wrong hash" }
    sherpa.parentFile.mkdirs()
    sherpa.writeBytes(bytes)
}

android {
    namespace = "io.github.ccjake.morekeyboard"
    compileSdk {
        version = release(36) { minorApiLevel = 1 }
    }
    buildToolsVersion = "36.1.0"
    ndkVersion = "30.0.16248370"

    defaultConfig {
        applicationId = "io.github.ccjake.morekeyboard"
        minSdk = 26
        targetSdk = 36
        // A release passes the number of commits and the tag, so that every version updates the previous one.
        versionCode = (findProperty("mk.versionCode") as String?)?.toInt() ?: 1
        versionName = findProperty("mk.versionName") as String? ?: "0.1"
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
        externalNativeBuild {
            cmake {
                targets += "morekeyboard"
                // The dictionaries are too slow in an unoptimised build.
                arguments += "-DCMAKE_BUILD_TYPE=RelWithDebInfo"
            }
        }
    }
    // The release key comes from the environment (GitHub Actions secrets) and is never in the repository.
    val keystore = System.getenv("MK_KEYSTORE")
    signingConfigs {
        if (keystore != null) {
            create("release") {
                storeFile = file(keystore)
                storePassword = System.getenv("MK_KEYSTORE_PASSWORD")
                keyAlias = System.getenv("MK_KEY_ALIAS")
                keyPassword = System.getenv("MK_KEY_PASSWORD") ?: System.getenv("MK_KEYSTORE_PASSWORD")
            }
        }
    }
    buildTypes {
        release {
            // Code names are used by JNI; shrinking would break them.
            isMinifyEnabled = false
            if (keystore != null) signingConfig = signingConfigs.getByName("release")
        }
    }
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1+"
        }
    }
    // The same dictionaries as on Windows.
    sourceSets["main"].assets.directories.add("../../data/dict")
    lint { abortOnError = true }
}

// 30 MB for emulators only: there the released app has no voice input.
androidComponents {
    onVariants(selector().withBuildType("release")) {
        it.packaging.jniLibs.excludes.add("**/x86_64/libsherpa-onnx-jni.so")
    }
}

dependencies {
    implementation(files(sherpa))
    androidTestImplementation("androidx.test:runner:1.7.0")
    androidTestImplementation("androidx.test.ext:junit:1.3.0")
}
