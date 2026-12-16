import java.util.Properties

plugins {
    id("com.android.application")
}

// The libraries of deps.sh (one folder per ABI): -Preg2.deps=<prefix>, reg2.deps in local.properties, or REG2_ANDROID_DEPS.
val localProperties = Properties().apply {
    val f = rootProject.file("local.properties")
    if (f.exists()) f.inputStream().use { load(it) }
}
fun setting(name: String, env: String): String? =
    providers.gradleProperty(name).orNull ?: localProperties.getProperty(name) ?: System.getenv(env)

val deps = setting("reg2.deps", "REG2_ANDROID_DEPS")
    ?: throw GradleException("Build the libraries with port/android/deps.sh, then pass their prefix as -Preg2.deps=<prefix>")
val reg2Version = setting("reg2.version", "REG2_VERSION") ?: "0.1.0-dev"
// One APK for every ABI listed: arm64-v8a and armeabi-v7a, or for example -Preg2.abis=x86_64 for an emulator.
val abis = (setting("reg2.abis", "REG2_ANDROID_ABIS") ?: "arm64-v8a,armeabi-v7a").split(",").map { it.trim() }

// libSDL3.so beside the app's own libraries.
val generatedJniLibs = layout.buildDirectory.dir("generated/reg2/jniLibs")
val copySdl by tasks.registering(Copy::class) {
    for (abi in abis) {
        from("$deps/$abi/lib/libSDL3.so") { into(abi) }
    }
    into(generatedJniLibs)
}

// The libraries' licenses (deps.sh) in the APK, as assets/licenses.
val generatedAssets = layout.buildDirectory.dir("generated/reg2/assets")
val copyLicenses by tasks.registering(Copy::class) {
    from("$deps/${abis[0]}/licenses")
    into(generatedAssets.map { it.dir("licenses") })
}

android {
    namespace = "org.reg2"
    compileSdk = 36
    ndkVersion = "29.0.14206865"

    defaultConfig {
        // Beside the released app, to compare: the netcode packages' build (reG2-project/reG2#197)
        applicationId = "io.github.reG2_project.reG2.packages"
        minSdk = (property("reg2.minSdk") as String).toInt()
        targetSdk = 36
        versionName = reg2Version
        // x.y.z as xxyyzz, a release's number above the previous one's.
        val parts = Regex("^(\\d+)\\.(\\d+)\\.(\\d+)").find(reg2Version)?.destructured?.toList()?.map { it.toInt() }
            ?: throw GradleException("reg2.version $reg2Version does not start with x.y.z")
        if (parts[1] > 99 || parts[2] > 99) throw GradleException("reg2.version $reg2Version: y and z must be below 100")
        versionCode = parts[0] * 10000 + parts[1] * 100 + parts[2]
        ndk {
            abiFilters += abis
        }
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    "-DGTA2_ANDROID_DEPS=$deps",
                    "-DGTA2_VERSION=$reg2Version",
                )
                // Reproducible: no checkout or library path in the binaries.
                val prefixMaps = listOf(
                    "-ffile-prefix-map=${rootProject.file("../..").canonicalPath}=.",
                    "-ffile-prefix-map=${File(deps).canonicalPath}=/deps",
                )
                cFlags += prefixMaps
                cppFlags += prefixMaps
                targets += "gta2"
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("../../CMakeLists.txt")
            version = "3.31.6"
        }
    }

    sourceSets["main"].apply {
        java.srcDir("$deps/${abis[0]}/sdl-java")
        jniLibs.srcDir(generatedJniLibs)
        assets.srcDir(generatedAssets)
    }

    // Release signing from the environment (the CI's secrets): REG2_KEYSTORE (a path), REG2_KEYSTORE_PASSWORD,
    // REG2_KEY_ALIAS and REG2_KEY_PASSWORD. Without them the release APK is left unsigned.
    val keystore = System.getenv("REG2_KEYSTORE")
    if (!keystore.isNullOrEmpty()) {
        signingConfigs.create("release") {
            storeFile = file(keystore)
            storePassword = System.getenv("REG2_KEYSTORE_PASSWORD")
            keyAlias = System.getenv("REG2_KEY_ALIAS")
            keyPassword = System.getenv("REG2_KEY_PASSWORD")
        }
    }

    buildTypes {
        getByName("release") {
            isMinifyEnabled = false
            // PNGs as committed: aapt2's crunching may differ between machines, which breaks reproducible builds.
            isCrunchPngs = false
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
            signingConfigs.findByName("release")?.let { signingConfig = it }
        }
        getByName("debug") {
            // The game's own code is the slow part: optimised in the debug APK too.
            externalNativeBuild {
                cmake {
                    arguments += "-DCMAKE_BUILD_TYPE=RelWithDebInfo"
                }
            }
        }
    }

    packaging {
        jniLibs {
            // Uncompressed and page aligned: loaded in place from the APK.
            useLegacyPackaging = false
        }
    }

    lint {
        abortOnError = false
    }

    // No dependency metadata block (encrypted for Google Play): F-Droid and reproducible builds refuse it.
    dependenciesInfo {
        includeInApk = false
        includeInBundle = false
    }
}

tasks.named("preBuild") {
    dependsOn(copySdl, copyLicenses)
}
