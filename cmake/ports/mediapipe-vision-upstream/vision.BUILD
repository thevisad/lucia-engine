load("@rules_cc//cc:cc_binary.bzl", "cc_binary")

package(default_visibility = ["//visibility:public"])

licenses(["notice"])

# The vision tasks the engine uses, and nothing else.
cc_binary(
    name = "libmediapipe_vision.so",
    linkopts = select({
        "@platforms//os:linux": [
            "-Wl,-soname=libmediapipe_vision.so",
            "-Wl,--version-script=$(location //mediapipe/tasks/c:mediapipe_tasks_c_version_script.lds)",
            "-fvisibility=hidden",
        ],
        "//conditions:default": [],
    }),
    linkshared = True,
    linkstatic = True,
    deps = [
        "//mediapipe/tasks/c:mediapipe_tasks_c_version_script.lds",
        "//mediapipe/tasks/c/core:common",
        "//mediapipe/tasks/c/vision/core:image_c_lib",
        "//mediapipe/tasks/c/vision/face_landmarker:face_landmarker_c_lib",
        "//mediapipe/tasks/c/vision/gesture_recognizer:gesture_recognizer_c_lib",
        "//mediapipe/tasks/c/vision/object_detector:object_detector_c_lib",
        "//mediapipe/tasks/c/vision/pose_landmarker:pose_landmarker_c_lib",
    ],
)
