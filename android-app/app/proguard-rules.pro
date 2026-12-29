# release 已开启 R8 代码压缩（2026-11-06）。规则只保留“通过名称/反射/JNI 访问”的类。

# 保留崩溃堆栈的文件名与行号；用随包产出的 mapping.txt 还原（每个发布版本必须留存其 mapping）。
-keepattributes SourceFile,LineNumberTable,Signature,InnerClasses,EnclosingMethod,*Annotation*
-renamesourcefileattribute SourceFile

# sherpa-onnx（语音转文字）：JNI 按类名/字段名回调 Kotlin 对象。
-keep class com.k2fsa.sherpa.onnx.** { *; }
-keepclasseswithmembernames class * { native <methods>; }

# JNA：e2ee-core 的 C ABI 绑定（接口、结构体、回调靠反射映射）。
-keep class com.sun.jna.** { *; }
-keep class * implements com.sun.jna.Library { *; }
-keep class * extends com.sun.jna.Structure { *; }
-keep class * implements com.sun.jna.Callback { *; }
-dontwarn java.awt.**
-dontwarn com.sun.jna.**

# OkHttp 可选的 TLS 提供方，Android 上不存在。
-dontwarn org.bouncycastle.**
-dontwarn org.conscrypt.**
-dontwarn org.openjsse.**
