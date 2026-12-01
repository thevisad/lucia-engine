load("@rules_cc//cc:cc_binary.bzl", "cc_binary")

package(default_visibility = ["//visibility:public"])

licenses(["notice"])

DEPS = [
    "//mediapipe/tasks/c/core:common",
    "//mediapipe/tasks/c/vision/core:image_c_lib",
    "//mediapipe/tasks/c/vision/face_landmarker:face_landmarker_c_lib",
    "//mediapipe/tasks/c/vision/gesture_recognizer:gesture_recognizer_c_lib",
    "//mediapipe/tasks/c/vision/object_detector:object_detector_c_lib",
    "//mediapipe/tasks/c/vision/pose_landmarker:pose_landmarker_c_lib",
]

# The vision tasks the engine uses, and nothing else.
cc_binary(
    name = "libmediapipe_vision.so",
    linkopts = [
        "-Wl,-soname=libmediapipe_vision.so",
        "-Wl,--version-script=$(location //mediapipe/tasks/c:mediapipe_tasks_c_version_script.lds)",
        "-fvisibility=hidden",
    ],
    linkshared = True,
    linkstatic = True,
    deps = DEPS + ["//mediapipe/tasks/c:mediapipe_tasks_c_version_script.lds"],
)

cc_binary(
    name = "libmediapipe_vision.dylib",
    linkopts = ["-Wl,-install_name,@rpath/libmediapipe_vision.dylib"],
    linkshared = True,
    linkstatic = True,
    deps = DEPS,
)

cc_binary(
    name = "mediapipe_vision.dll",
    linkshared = True,
    linkstatic = True,
    deps = DEPS,
)
