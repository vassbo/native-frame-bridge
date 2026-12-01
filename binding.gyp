{
  "targets": [
    {
      "target_name": "native_frame_bridge",
      "sources": [
        "src/native/addon.cpp"
      ],
      "include_dirs": [
        "<!@(node -p \"require('node-addon-api').include\")",
        "src/native"
      ],
      "defines": [
        "NAPI_VERSION=8"
      ],
      "cflags!": ["-fno-exceptions"],
      "cflags_cc!": ["-fno-exceptions"],
      "conditions": [
        [
          "OS=='win'",
          {
            "sources": [
              "src/native/spout_sender.cpp",
              "deps/spout2/SpoutDX.cpp",
              "deps/spout2/SpoutCopy.cpp",
              "deps/spout2/SpoutDirectX.cpp",
              "deps/spout2/SpoutFrameCount.cpp",
              "deps/spout2/SpoutSenderNames.cpp",
              "deps/spout2/SpoutSharedMemory.cpp",
              "deps/spout2/SpoutUtils.cpp"
            ],
            "include_dirs": [
              "deps/spout2"
            ],
            "defines": [
              "SPOUT_BUILD_STATIC",
              "NOMINMAX",
              "WIN32_LEAN_AND_MEAN"
            ],
            "libraries": [
              "d3d11.lib",
              "dxgi.lib",
              "shlwapi.lib",
              "version.lib"
            ],
            "msvs_settings": {
              "VCCLCompilerTool": {
                "ExceptionHandling": 1,
                "AdditionalOptions": ["/std:c++17", "/EHsc"]
              }
            }
          }
        ],
        [
          "OS=='mac'",
          {
            "sources": [
              "src/native/syphon_sender.mm"
            ],
            "xcode_settings": {
              "GCC_ENABLE_CPP_EXCEPTIONS": "YES",
              "CLANG_CXX_LIBRARY": "libc++",
              "CLANG_CXX_LANGUAGE_STANDARD": "c++17",
              "MACOSX_DEPLOYMENT_TARGET": "11.0",
              "OTHER_CFLAGS": ["-fobjc-arc", "-F<(module_root_dir)/deps/syphon"],
              "OTHER_CPLUSPLUSFLAGS": ["-fobjc-arc", "-std=c++17", "-F<(module_root_dir)/deps/syphon"],
              "FRAMEWORK_SEARCH_PATHS": ["<(module_root_dir)/deps/syphon"],
              "LD_RUNPATH_SEARCH_PATHS": ["@loader_path"]
            },
            "link_settings": {
              "libraries": [
                "-framework Metal",
                "-framework IOSurface",
                "-framework Foundation",
                "-framework CoreVideo",
                "-framework Syphon",
                "-F<(module_root_dir)/deps/syphon"
              ]
            },
            "copies": [
              {
                "destination": "<(PRODUCT_DIR)",
                "files": [
                  "<(module_root_dir)/deps/syphon/Syphon.framework"
                ]
              }
            ]
          }
        ],
        [
          "OS=='linux'",
          {
            "sources": [
              "src/native/pipewire_sender.cpp"
            ],
            "cflags_cc": [
              "-std=c++17",
              "-fexceptions"
            ],
            "include_dirs": [
              "<!@(pkg-config --cflags-only-I libpipewire-0.3 | sed s/-I//g)"
            ],
            "libraries": [
              "-ldl",
              "-lpthread"
            ]
          }
        ]
      ]
    }
  ]
}
