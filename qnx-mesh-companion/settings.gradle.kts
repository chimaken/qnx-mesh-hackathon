// settings.gradle.kts — qnx-mesh-companion
//
// Includes the Bridgewise Mesh SDK as a composite build.
//
// The SDK is a two-module Gradle build rooted at `mesh-sdk/android`
// (rootProject.name = "lorapay-mesh-sdk", modules :mesh-core and :mesh-android).
// includeBuild() must therefore point at that ROOT, not at the mesh-android
// subdirectory — pointing at the subdirectory fails because it has no
// settings.gradle of its own.
//
// Override the location with -PbridgewiseMeshSdkDir=<path> or by setting
// bridgewiseMeshSdkDir in gradle.properties.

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
// Composite build: the SDK root, so both :mesh-core and :mesh-android resolve.
// ---------------------------------------------------------------------------
val meshSdkDir: String = (providers.gradleProperty("bridgewiseMeshSdkDir")
    .orElse("../mesh-sdk/android")).get()

includeBuild(meshSdkDir) {
    dependencySubstitution {
        substitute(module("io.bridgewise:mesh-android"))
            .using(project(":mesh-android"))
    }
}
