// settings.gradle.kts — qnx-mesh-companion
//
// This is the Gradle settings file for the QNX Mesh Companion Android app.
// It includes the Bridgewise Mesh SDK as a composite build so that changes
// to the SDK are picked up immediately during hackathon development without
// publishing artifacts.
//
// Project layout:
//   lorapay-project/
//     mesh-sdk/android/mesh-android/   <-- SDK wrapper (composite include)
//     mesh-sdk/android/mesh-core/      <-- SDK core (pulled in by mesh-android)
//     qnx-mesh-companion/              <-- this app

pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}

dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.PREFER_SETTINGS)
    repositories {
        google()
        mavenCentral()
    }
}

rootProject.name = "qnx-mesh-companion"

include(":app")

// ---------------------------------------------------------------------------
// Composite build: pull in the mesh-android SDK module directly from the
// sibling directory so we can depend on it by project coordinates.
// The mesh-android module itself declares a dependency on mesh-core, which
// lives at ../mesh-sdk/android/mesh-core/ relative to this file.
// ---------------------------------------------------------------------------
includeBuild("../mesh-sdk/android/mesh-android") {
    dependencySubstitution {
        // If the SDK publishes under a known group:name, substitute it here.
        // Adjust the module string to match the SDK's actual Maven coordinates.
        substitute(module("io.bridgewise:mesh-android")).using(project(":"))
    }
}

</content>