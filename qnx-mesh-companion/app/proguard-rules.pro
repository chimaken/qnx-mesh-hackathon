# ProGuard rules for qnx-mesh-companion (release builds only).
#
# Keep the Bridgewise Mesh SDK's public API: the bridge calls
# BridgewiseMesh.init()/sendFrame() reflectively-typed callbacks, and the SDK
# is compiled in from source via the composite build in settings.gradle.kts.
-keep class io.bridgewise.mesh.** { *; }

# Kotlin coroutines internals used by the SDK's executor runtime.
-dontwarn kotlinx.coroutines.**

# Keep source file / line numbers for readable crash reports.
-keepattributes SourceFile,LineNumberTable
-renamesourcefileattribute SourceFile
