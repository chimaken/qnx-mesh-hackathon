// app/build.gradle.kts — qnx-mesh-companion
//
// App-level Gradle build script for the QNX Mesh Companion.
// Targets Android SDK 34, minimum SDK 24 (Android 7.0+).
// Depends on the Bridgewise Mesh Android SDK via composite build
// (see settings.gradle.kts for the includeBuild declaration).

plugins {
    // Must match the Bridgewise Mesh SDK's own toolchain (mesh-sdk/android/build.gradle):
    // AGP 8.11.1 + Kotlin 2.2.0. A lower AGP fails with
    // "Minimum supported Gradle version is 8.13".
    id("com.android.application") version "8.11.1"
    id("org.jetbrains.kotlin.android") version "2.2.0"
}

android {
    namespace = "io.bridgewise.qnxcompanion"
    // The SDK compiles against SDK 36 (meshCompileSdk in its root build.gradle).
    compileSdk = 36

    defaultConfig {
        applicationId = "io.bridgewise.qnxcompanion"
        minSdk = 24
        targetSdk = 34
        versionCode = 1
        versionName = "1.0.0-hackathon"

        // The UDP port the companion listens on for frames from the QNX bridge.
        buildConfigField("int", "UDP_LISTEN_PORT", "9876")

        // Mesh backend URL used during SDK init. Override for a local Cloud:
        //   ./gradlew assembleDebug -PmeshBaseUrl=http://192.168.43.132:8100
        val meshBaseUrl = (project.findProperty("meshBaseUrl") as String?)
            ?: "https://mesh.lorapay.io"
        buildConfigField("String", "MESH_BASE_URL", "\"$meshBaseUrl\"")

        // App key identifying this app to the Cloud. It is public by design —
        // it ships inside the APK. Override for a local Cloud:
        //   ./gradlew assembleDebug -PmeshAppKey=mk_live_...
        val meshAppKey = (project.findProperty("meshAppKey") as String?)
            ?: "mk_test_hackathon_demo_key"
        buildConfigField("String", "MESH_APP_KEY", "\"$meshAppKey\"")

        // The Cloud's public key (PEM or base64 SPKI). Pinning it lets the
        // app trust a local Cloud, whose key differs from the production
        // one built into the SDK. Override for a local Cloud:
        //   ./gradlew assembleDebug -PmeshCloudPublicKey="-----BEGIN PUBLIC KEY-----..."
        val meshCloudPublicKey = (project.findProperty("meshCloudPublicKey") as String?) ?: ""
        buildConfigField("String", "MESH_CLOUD_PUBLIC_KEY", "\"$meshCloudPublicKey\"")
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    // Kotlin 2.x replaced the kotlinOptions.jvmTarget string with this DSL.
    kotlin {
        compilerOptions {
            jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17)
        }
    }

    buildFeatures {
        buildConfig = true
        viewBinding = true
    }
}

dependencies {
    // -----------------------------------------------------------------------
    // Bridgewise Mesh SDK
    // Pulled in via the composite build declared in settings.gradle.kts.
    // The SDK wraps mesh-core and exposes BridgewiseMesh.init() / sendFrame().
    // -----------------------------------------------------------------------
    implementation("io.bridgewise:mesh-android")

    // AndroidX core
    implementation("androidx.core:core-ktx:1.12.0")
    implementation("androidx.appcompat:appcompat:1.6.1")
    implementation("com.google.android.material:material:1.11.0")
    implementation("androidx.constraintlayout:constraintlayout:2.1.4")

    // Coroutines for async UDP listening and mesh operations
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.7.3")

    // Lifecycle components so we can tie the listener to the activity
    implementation("androidx.lifecycle:lifecycle-runtime-ktx:2.7.0")
}
