plugins {
    alias(libs.plugins.android.application)
}

android {
    namespace = "com.koh.myapplication"
    compileSdk {
        version = release(37)
    }

    defaultConfig {
        // Play Store ID -- must match the app created in Play Console
        // (com.maximozzilla.koh). Never change it after the first upload.
        // `namespace` above stays com.koh.myapplication on purpose: the native
        // JNI function names depend on the Kotlin package, not on this ID.
        applicationId = "com.maximozzilla.koh"
        minSdk = 30
        targetSdk = 37
        versionCode = 2
        versionName = "1.0"

        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
    }

    buildTypes {
        release {
            optimization {
                enable = false
            }
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }
    buildFeatures {
        prefab = true
    }
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }
}

dependencies {
    implementation(libs.androidx.appcompat)
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.games.activity)
    implementation(libs.material)
    testImplementation(libs.junit)
    androidTestImplementation(libs.androidx.espresso.core)
    androidTestImplementation(libs.androidx.junit)
}