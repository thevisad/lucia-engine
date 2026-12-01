#pragma once

#include "mediapipe/tasks/c/core/common.h"
#include "mediapipe/tasks/c/vision/core/image.h"
#include "mediapipe/tasks/c/vision/core/image_processing_options.h"
#include "mediapipe/tasks/c/vision/face_landmarker/face_landmarker.h"
#include "mediapipe/tasks/c/vision/gesture_recognizer/gesture_recognizer.h"
#include "mediapipe/tasks/c/vision/object_detector/object_detector.h"
#include "mediapipe/tasks/c/vision/pose_landmarker/pose_landmarker.h"

#include <string>

namespace GameEngine::Vision
{

/// MediaPipe's vision library (libmediapipe_vision, beside the executable), loaded when a watcher first looks for
/// something, so a game that never does carries none of its cost.
struct MediaPipe
{
    /// The library, or null with the reason in `error`.
    static const MediaPipe* Load(std::string& error);

    decltype(&MpErrorFree) ErrorFree = nullptr;
    decltype(&MpImageCreateFromUint8Data) ImageCreate = nullptr;
    decltype(&MpImageFree) ImageFree = nullptr;
    decltype(&MpFaceLandmarkerCreate) FaceCreate = nullptr;
    decltype(&MpFaceLandmarkerDetectForVideo) FaceDetect = nullptr;
    decltype(&MpFaceLandmarkerCloseResult) FaceCloseResult = nullptr;
    decltype(&MpFaceLandmarkerClose) FaceClose = nullptr;
    decltype(&MpGestureRecognizerCreate) HandCreate = nullptr;
    decltype(&MpGestureRecognizerRecognizeForVideo) HandDetect = nullptr;
    decltype(&MpGestureRecognizerCloseResult) HandCloseResult = nullptr;
    decltype(&MpGestureRecognizerClose) HandClose = nullptr;
    decltype(&MpPoseLandmarkerCreate) BodyCreate = nullptr;
    decltype(&MpPoseLandmarkerDetectForVideo) BodyDetect = nullptr;
    decltype(&MpPoseLandmarkerCloseResult) BodyCloseResult = nullptr;
    decltype(&MpPoseLandmarkerClose) BodyClose = nullptr;
    decltype(&MpObjectDetectorCreate) ObjectCreate = nullptr;
    decltype(&MpObjectDetectorDetectForVideo) ObjectDetect = nullptr;
    decltype(&MpObjectDetectorCloseResult) ObjectCloseResult = nullptr;
    decltype(&MpObjectDetectorClose) ObjectClose = nullptr;
};

} // namespace GameEngine::Vision
