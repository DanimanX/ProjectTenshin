plugins {
    id("com.android.application")
}

val tenshinVersionName = (project.findProperty("tenshinVersionName") as String?) ?: "1.2.0"
val tenshinVersionCode = ((project.findProperty("tenshinVersionCode") as String?) ?: "10200").toInt()
val tenshinSdl3Src = (project.findProperty("tenshinSdl3Src") as String?)
    ?: System.getenv("TENSHIN_SDL3_SRC")
    ?: file("../../build-android/SDL3-3.4.12").absolutePath
val tenshinImGuiSrc = (project.findProperty("tenshinImGuiSrc") as String?)
    ?: System.getenv("TENSHIN_IMGUI_SRC")
    ?: ""
val tenshinProgramDir = (project.findProperty("tenshinProgramDir") as String?)
    ?: System.getenv("RECOMP_PROGRAM_DIR")
    ?: ""
val tenshinProgramManifest = (project.findProperty("tenshinProgramManifest") as String?)
    ?: System.getenv("RECOMP_PROGRAM_MANIFEST_SHA256")
    ?: ""
val tenshinProgramEbp = (project.findProperty("tenshinProgramEbp") as String?)
    ?: System.getenv("RECOMP_PROGRAM_EBP_EXPECTED")
    ?: ""
val tenshinDoa3Jp = (project.findProperty("tenshinDoa3Jp") as String?) ?: "OFF"
val tenshinDoa3Eur = (project.findProperty("tenshinDoa3Eur") as String?) ?: "OFF"
val tenshinShadercLib = (project.findProperty("tenshinShadercLib") as String?)
    ?: System.getenv("TENSHIN_SHADERC_LIB")
    ?: ""

val releaseKeystore = System.getenv("PROJECTTENSHIN_KEYSTORE")?.takeIf { it.isNotBlank() }?.let { file(it) }
val releaseStorePassword = System.getenv("PROJECTTENSHIN_KEYSTORE_PASSWORD")
val releaseKeyAlias = System.getenv("PROJECTTENSHIN_KEY_ALIAS")
val releaseKeyPassword = System.getenv("PROJECTTENSHIN_KEY_PASSWORD")
val hasReleaseSigning = releaseKeystore?.isFile == true &&
    !releaseStorePassword.isNullOrBlank() &&
    !releaseKeyAlias.isNullOrBlank() &&
    !releaseKeyPassword.isNullOrBlank()

android {
    namespace = "org.danimanx.projecttenshin"
    compileSdk = 36
    ndkVersion = "27.0.12077973"

    defaultConfig {
        applicationId = "org.danimanx.projecttenshin"
        minSdk = 26
        targetSdk = 36
        versionCode = tenshinVersionCode
        versionName = tenshinVersionName

        ndk {
            abiFilters += listOf("arm64-v8a")
        }

        externalNativeBuild {
            cmake {
                val args = mutableListOf(
                    "-DANDROID_STL=c++_shared",
                    "-DCMAKE_BUILD_TYPE=Release",
                    "-DRECOMP_APP_VERSION=$tenshinVersionName",
                    "-DRECOMP_SDL3_SRC=$tenshinSdl3Src",
                    "-DRECOMP_NETPLAY_VERSION=android-$tenshinVersionName"
                )
                if (tenshinImGuiSrc.isNotBlank()) {
                    args += "-DFETCHCONTENT_SOURCE_DIR_IMGUI=$tenshinImGuiSrc"
                }
                if (tenshinShadercLib.isNotBlank()) {
                    args += "-DRECOMP_SHADERC_STATIC_LIB=$tenshinShadercLib"
                }
                if (tenshinProgramDir.isNotBlank() && tenshinProgramManifest.isNotBlank()) {
                    args += "-DRECOMP_PROGRAM_DIR=$tenshinProgramDir"
                    args += "-DRECOMP_PROGRAM_MANIFEST_SHA256=$tenshinProgramManifest"
                    if (tenshinProgramEbp.isNotBlank()) {
                        args += "-DRECOMP_PROGRAM_EBP_EXPECTED=$tenshinProgramEbp"
                    }
                    args += "-DRECOMP_DOA3_JP=$tenshinDoa3Jp"
                    args += "-DRECOMP_DOA3_EUR=$tenshinDoa3Eur"
                }
                arguments += args
                cFlags += listOf("-O2", "-DNDEBUG")
                cppFlags += listOf("-O2", "-DNDEBUG")
                targets += listOf("SDL3-shared", "recomp_android_vulkan", "tenshin_android")
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("../../../recomp-runtime/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    sourceSets {
        getByName("main") {
            java.srcDirs(
                "src/main/java",
                "$tenshinSdl3Src/android-project/app/src/main/java"
            )
            assets.srcDirs("src/main/assets")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    signingConfigs {
        if (hasReleaseSigning) {
            create("release") {
                storeFile = releaseKeystore
                storePassword = releaseStorePassword
                keyAlias = releaseKeyAlias
                keyPassword = releaseKeyPassword
                enableV1Signing = true
                enableV2Signing = true
                enableV3Signing = true
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            isShrinkResources = false
            signingConfig = signingConfigs.findByName("release") ?: signingConfigs.getByName("debug")
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = false
        }
    }
}
