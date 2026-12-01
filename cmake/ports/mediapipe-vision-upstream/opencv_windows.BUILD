# The port's own OpenCV: one static library of its basic modules.
licenses(["notice"])

exports_files(["LICENSE"])

cc_library(
    name = "opencv",
    srcs = glob(["staticlib/*.lib"]),
    hdrs = glob(["include/opencv2/**/*.h*"]),
    includes = ["include/"],
    linkopts = [
        "-DEFAULTLIB:advapi32.lib",
        "-DEFAULTLIB:comdlg32.lib",
        "-DEFAULTLIB:gdi32.lib",
        "-DEFAULTLIB:ole32.lib",
        "-DEFAULTLIB:oleaut32.lib",
        "-DEFAULTLIB:shell32.lib",
        "-DEFAULTLIB:user32.lib",
    ],
    linkstatic = 1,
    visibility = ["//visibility:public"],
)
