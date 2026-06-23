package com.openflightp;

import androidx.appcompat.app.AppCompatActivity;

import android.os.Bundle;
import android.widget.TextView;

import com.openflightp.databinding.ActivityMainBinding;

public class MainActivity extends AppCompatActivity {

    // Step 1 (M1) of build_plan.md: load the C++20 native engine. The
    // library name is defined in app/src/main/cpp/CMakeLists.txt as
    // `aviation_engine`.
    static {
        System.loadLibrary("aviation_engine");
    }

    private ActivityMainBinding binding;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        binding = ActivityMainBinding.inflate(getLayoutInflater());
        setContentView(binding.getRoot());

        // Display the C++ handshake string. This is the M1 verification
        // path: if the TextView populates, the CMake/NDK build, JNI
        // linkage, and System.loadLibrary call are all proven working.
        TextView tv = binding.sampleText;
        tv.setText(nativeHandshake());
    }

    /**
     * Native handshake declared in app/src/main/cpp/native-lib.cpp.
     * Returns a stable, machine-parseable string of the form
     * "AviationNavigationEngine/&lt;version&gt; M1-Handshake OK" so the
     * Java layer can confirm the native engine compiled and loaded.
     */
    public static native String nativeHandshake();
}
