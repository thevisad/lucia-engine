#include "SightTask.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <span>
#include <string_view>
#include <utility>

namespace GameEngine::Vision
{

namespace
{
constexpr int kMostFaces = 2;
constexpr int kMostHands = 4;
constexpr int kMostObjects = 8;
constexpr float kObjectScore = 0.4f;
constexpr float kGestureScore = 0.5f;
constexpr std::uint32_t kWrist = 0;
constexpr std::uint32_t kMiddleKnuckle = 9;
constexpr std::array<std::uint32_t, 5> kPalm = {0, 5, 9, 13, 17};

// Takes MediaPipe's error text, and frees it.
std::string TakeError(const MediaPipe& library, char* text)
{
    std::string error = text != nullptr ? text : "no reason given";
    if (text != nullptr)
        library.ErrorFree(text);
    return error;
}

BaseOptions Model(const std::string& path)
{
    BaseOptions options{};
    options.model_asset_path = path.c_str();
    options.delegate = CPU;
    return options;
}

template <typename Points>
std::vector<float> Positions(const Points& points, std::uint32_t count)
{
    std::vector<float> positions;
    positions.reserve(static_cast<std::size_t>(count) * 3u);
    for (std::uint32_t index = 0; index < count; ++index)
        positions.insert(positions.end(), {points[index].x, points[index].y, points[index].z});
    return positions;
}

const Category* Surest(const Categories& categories)
{
    const Category* surest = nullptr;
    for (std::uint32_t index = 0; index < categories.categories_count; ++index)
        if (surest == nullptr || categories.categories[index].score > surest->score)
            surest = &categories.categories[index];
    return surest;
}

Script::Gesture NamedGesture(std::string_view name)
{
    constexpr std::array<std::pair<std::string_view, Script::Gesture>, 7> kNames = {{
        {"Closed_Fist", Script::Gesture::ClosedFist},
        {"Open_Palm", Script::Gesture::OpenPalm},
        {"Pointing_Up", Script::Gesture::PointingUp},
        {"Thumb_Down", Script::Gesture::ThumbDown},
        {"Thumb_Up", Script::Gesture::ThumbUp},
        {"Victory", Script::Gesture::Victory},
        {"ILoveYou", Script::Gesture::ILoveYou},
    }};
    const auto at = std::find_if(kNames.begin(), kNames.end(), [&](const auto& one) { return one.first == name; });
    return at != kNames.end() ? at->second : Script::Gesture::None;
}

// The head's place and turn from MediaPipe's face transform: column major, right-handed, the face looking along +z
// toward the camera, in centimeters. The script's z is away from the camera.
void ReadHead(const Matrix& transform, Script::Face& face)
{
    if (transform.rows != 4 || transform.cols != 4 || transform.data == nullptr)
        return;
    const float* m = transform.data;
    face.position = Mathematics::Vector3(m[12], m[13], -m[14]);
    face.yaw = std::atan2(m[8], m[10]);
    face.pitch = std::asin(std::clamp(m[9], -1.0f, 1.0f));
    face.roll = std::atan2(m[1], m[0]);
}

class FaceSight final : public SightTask
{
  public:
    explicit FaceSight(const MediaPipe& library) : m_Library(library) {}

    ~FaceSight() override
    {
        char* text = nullptr;
        if (m_Task != nullptr && m_Library.FaceClose(m_Task, &text) != kMpOk)
            TakeError(m_Library, text);
    }

    bool Open(const std::string& model, std::string& error)
    {
        FaceLandmarkerOptions options{};
        options.base_options = Model(model);
        options.running_mode = VIDEO;
        options.num_faces = kMostFaces;
        options.output_face_blendshapes = true;
        options.output_facial_transformation_matrixes = true;
        char* text = nullptr;
        if (m_Library.FaceCreate(&options, &m_Task, &text) == kMpOk)
            return true;
        error = TakeError(m_Library, text);
        return false;
    }

    bool Look(MpImagePtr image, Mathematics::Vector2, std::int64_t milliseconds, Seen& seen, std::string& error) override
    {
        FaceLandmarkerResult result{};
        char* text = nullptr;
        if (m_Library.FaceDetect(m_Task, image, nullptr, milliseconds, &result, &text) != kMpOk)
        {
            error = TakeError(m_Library, text);
            return false;
        }
        seen.faces.clear();
        for (std::uint32_t index = 0; index < result.face_landmarks_count; ++index)
        {
            const NormalizedLandmarks& points = result.face_landmarks[index];
            if (points.landmarks_count == 0)
                continue;
            SeenFace& one = seen.faces.emplace_back();
            one.points = Positions(points.landmarks, points.landmarks_count);
            ReadBox(points, one.face);
            if (index < result.facial_transformation_matrixes_count)
                ReadHead(result.facial_transformation_matrixes[index], one.face);
            if (index < result.face_blendshapes_count)
                ReadExpression(result.face_blendshapes[index], one, seen.expressionNames);
        }
        m_Library.FaceCloseResult(&result);
        return true;
    }

  private:
    static void ReadBox(const NormalizedLandmarks& points, Script::Face& face)
    {
        float left = 1.0f, top = 1.0f, right = 0.0f, bottom = 0.0f;
        for (std::uint32_t index = 0; index < points.landmarks_count; ++index)
        {
            left = std::min(left, points.landmarks[index].x);
            top = std::min(top, points.landmarks[index].y);
            right = std::max(right, points.landmarks[index].x);
            bottom = std::max(bottom, points.landmarks[index].y);
        }
        face.corner = Mathematics::Vector2(left, top);
        face.size = Mathematics::Vector2(std::max(0.0f, right - left), std::max(0.0f, bottom - top));
    }

    static void ReadExpression(const Categories& shapes, SeenFace& one, std::vector<std::string>& names)
    {
        const bool first = names.empty();
        for (std::uint32_t index = 0; index < shapes.categories_count; ++index)
        {
            one.expression.push_back(shapes.categories[index].score);
            if (first)
                names.emplace_back(shapes.categories[index].category_name != nullptr ? shapes.categories[index].category_name : "");
        }
    }

    const MediaPipe& m_Library;
    MpFaceLandmarkerPtr m_Task = nullptr;
};

class HandSight final : public SightTask
{
  public:
    explicit HandSight(const MediaPipe& library) : m_Library(library) {}

    ~HandSight() override
    {
        char* text = nullptr;
        if (m_Task != nullptr && m_Library.HandClose(m_Task, &text) != kMpOk)
            TakeError(m_Library, text);
    }

    bool Open(const std::string& model, std::string& error)
    {
        GestureRecognizerOptions options{};
        options.base_options = Model(model);
        options.running_mode = VIDEO;
        options.num_hands = kMostHands;
        options.canned_gestures_classifier_options.max_results = 1;
        options.custom_gestures_classifier_options.max_results = 1;
        char* text = nullptr;
        if (m_Library.HandCreate(&options, &m_Task, &text) == kMpOk)
            return true;
        error = TakeError(m_Library, text);
        return false;
    }

    bool Look(MpImagePtr image, Mathematics::Vector2 size, std::int64_t milliseconds, Seen& seen, std::string& error) override
    {
        GestureRecognizerResult result{};
        char* text = nullptr;
        if (m_Library.HandDetect(m_Task, image, nullptr, milliseconds, &result, &text) != kMpOk)
        {
            error = TakeError(m_Library, text);
            return false;
        }
        seen.hands.clear();
        for (std::uint32_t index = 0; index < result.hand_landmarks_count; ++index)
        {
            const NormalizedLandmarks& points = result.hand_landmarks[index];
            if (points.landmarks_count <= kPalm.back())
                continue;
            SeenHand& one = seen.hands.emplace_back();
            one.points = Positions(points.landmarks, points.landmarks_count);
            ReadPalm(points, size.x / size.y, one.hand);
            if (index < result.handedness_count)
                if (const Category* side = Surest(result.handedness[index]); side != nullptr && side->category_name != nullptr)
                    one.hand.right = std::string_view(side->category_name) == "Right";
            if (index < result.gestures_count)
                if (const Category* shape = Surest(result.gestures[index]); shape != nullptr && shape->category_name != nullptr)
                {
                    one.hand.score = shape->score;
                    one.hand.gesture = shape->score >= kGestureScore ? NamedGesture(shape->category_name) : Script::Gesture::None;
                }
        }
        m_Library.HandCloseResult(&result);
        return true;
    }

  private:
    static void ReadPalm(const NormalizedLandmarks& points, float aspect, Script::Hand& hand)
    {
        float x = 0.0f, y = 0.0f;
        for (const std::uint32_t index : kPalm)
        {
            x += points.landmarks[index].x / static_cast<float>(kPalm.size());
            y += points.landmarks[index].y / static_cast<float>(kPalm.size());
        }
        hand.palm = Mathematics::Vector2(x, y);
        const NormalizedLandmark& wrist = points.landmarks[kWrist];
        const NormalizedLandmark& knuckle = points.landmarks[kMiddleKnuckle];
        hand.length = std::hypot((wrist.x - knuckle.x) * aspect, wrist.y - knuckle.y);
    }

    const MediaPipe& m_Library;
    MpGestureRecognizerPtr m_Task = nullptr;
};

class BodySight final : public SightTask
{
  public:
    explicit BodySight(const MediaPipe& library) : m_Library(library) {}

    ~BodySight() override
    {
        char* text = nullptr;
        if (m_Task != nullptr && m_Library.BodyClose(m_Task, &text) != kMpOk)
            TakeError(m_Library, text);
    }

    bool Open(const std::string& model, std::string& error)
    {
        PoseLandmarkerOptions options{};
        options.base_options = Model(model);
        options.running_mode = VIDEO;
        char* text = nullptr;
        if (m_Library.BodyCreate(&options, &m_Task, &text) == kMpOk)
            return true;
        error = TakeError(m_Library, text);
        return false;
    }

    bool Look(MpImagePtr image, Mathematics::Vector2, std::int64_t milliseconds, Seen& seen, std::string& error) override
    {
        PoseLandmarkerResult result{};
        char* text = nullptr;
        if (m_Library.BodyDetect(m_Task, image, nullptr, milliseconds, &result, &text) != kMpOk)
        {
            error = TakeError(m_Library, text);
            return false;
        }
        seen.body.clear();
        if (result.pose_landmarks_count > 0)
        {
            const NormalizedLandmarks& points = result.pose_landmarks[0];
            for (std::uint32_t index = 0; index < points.landmarks_count; ++index)
            {
                const NormalizedLandmark& point = points.landmarks[index];
                seen.body.insert(seen.body.end(), {point.x, point.y, point.z, point.has_visibility ? point.visibility : 1.0f});
            }
        }
        m_Library.BodyCloseResult(&result);
        return true;
    }

  private:
    const MediaPipe& m_Library;
    MpPoseLandmarkerPtr m_Task = nullptr;
};

class ObjectSight final : public SightTask
{
  public:
    explicit ObjectSight(const MediaPipe& library) : m_Library(library) {}

    ~ObjectSight() override
    {
        char* text = nullptr;
        if (m_Task != nullptr && m_Library.ObjectClose(m_Task, &text) != kMpOk)
            TakeError(m_Library, text);
    }

    bool Open(const std::string& model, std::string& error)
    {
        ObjectDetectorOptions options{};
        options.base_options = Model(model);
        options.running_mode = VIDEO;
        options.max_results = kMostObjects;
        options.score_threshold = kObjectScore;
        char* text = nullptr;
        if (m_Library.ObjectCreate(&options, &m_Task, &text) == kMpOk)
            return true;
        error = TakeError(m_Library, text);
        return false;
    }

    bool Look(MpImagePtr image, Mathematics::Vector2 size, std::int64_t milliseconds, Seen& seen, std::string& error) override
    {
        ObjectDetectorResult result{};
        char* text = nullptr;
        if (m_Library.ObjectDetect(m_Task, image, nullptr, milliseconds, &result, &text) != kMpOk)
        {
            error = TakeError(m_Library, text);
            return false;
        }
        seen.objects.clear();
        for (std::uint32_t index = 0; index < result.detections_count; ++index)
        {
            const Detection& found = result.detections[index];
            const Category* what = Surest({found.categories, found.categories_count});
            if (what == nullptr || what->category_name == nullptr)
                continue;
            SeenObject& one = seen.objects.emplace_back();
            one.name = what->category_name;
            one.score = what->score;
            one.x = static_cast<float>(found.bounding_box.left) / size.x;
            one.y = static_cast<float>(found.bounding_box.top) / size.y;
            one.width = static_cast<float>(found.bounding_box.right - found.bounding_box.left) / size.x;
            one.height = static_cast<float>(found.bounding_box.bottom - found.bounding_box.top) / size.y;
        }
        std::sort(seen.objects.begin(), seen.objects.end(),
                  [](const SeenObject& left, const SeenObject& right) { return left.score > right.score; });
        m_Library.ObjectCloseResult(&result);
        return true;
    }

  private:
    const MediaPipe& m_Library;
    MpObjectDetectorPtr m_Task = nullptr;
};

template <typename Task>
std::unique_ptr<SightTask> Opened(const MediaPipe& library, const std::string& model, std::string& error)
{
    auto task = std::make_unique<Task>(library);
    return task->Open(model, error) ? std::move(task) : nullptr;
}
} // namespace

std::unique_ptr<SightTask> SightTask::Create(const MediaPipe& library, Script::Sight sight, const std::string& modelPath,
                                             std::string& error)
{
    switch (sight)
    {
    case Script::Sight::Faces:
        return Opened<FaceSight>(library, modelPath, error);
    case Script::Sight::Hands:
        return Opened<HandSight>(library, modelPath, error);
    case Script::Sight::Bodies:
        return Opened<BodySight>(library, modelPath, error);
    case Script::Sight::Objects:
        return Opened<ObjectSight>(library, modelPath, error);
    }
    error = "there is no such sight";
    return nullptr;
}

} // namespace GameEngine::Vision
