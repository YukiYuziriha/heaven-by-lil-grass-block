#include "SpatialEqView.h"

#include <juce_opengl/juce_opengl.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <atomic>
#endif

namespace
{
using namespace juce::gl;
using Band = SpatialEqView::Band;
using Samples = SpatialEqView::Samples;
using Clock = std::chrono::steady_clock;

constexpr int columns = SpatialEqView::responseSize;
constexpr int reliefSteps = 24;
constexpr float defaultSpectrumSliceSpacing = 0.04f;

constexpr float halfWidth = 2.55f;
constexpr float halfDepth = 1.35f;
constexpr float floorY = -1.32f;
constexpr float dbLimit = 24.0f;

constexpr float dbScale = 0.048f;
constexpr float maxCameraZoom = 1.5f;
// Calibrate once against the original Front view at a 480-point plot height.
// These sizes are screen points, independent of plot dimensions, depth and orbit.
constexpr float referencePointsPerUnit = 240.0f * maxCameraZoom / 2.28f;
constexpr float markerPointsPerUnit = 1.2f * referencePointsPerUnit;
constexpr float markerRadius = 0.063f * markerPointsPerUnit;
constexpr float selectedMarkerRadius = 0.090f * markerPointsPerUnit;
constexpr float responseTraceHalfWidth = 0.006f;
constexpr int dragThreshold = 3;


float finiteOr(float value, float fallback = 0.0f)
{
    return std::isfinite(value) ? value : fallback;
}

float unit(float value, float fallback = 0.0f)
{
    return std::clamp(finiteOr(value, fallback), 0.0f, 1.0f);
}

float sampleX(int i) { return static_cast<float>(i) / (columns - 1); }
float worldX(float x) { return (2.0f * x - 1.0f) * halfWidth; }
float worldZ(float depth) { return (1.0f - 2.0f * depth) * halfDepth; }
float responseY(float db) { return std::clamp(db, -dbLimit, dbLimit) * dbScale; }
float positionAt(float x) { return std::clamp(0.5f * (x / halfWidth + 1.0f), 0.0f, 1.0f); }
float gainAt(float y) { return std::clamp(y / dbScale, -dbLimit, dbLimit); }
float mix(float a, float b, float t) { return a + (b - a) * t; }


struct Vec3
{
    float x, y, z;

    Vec3 operator+(Vec3 b) const { return { x + b.x, y + b.y, z + b.z }; }
    Vec3 operator*(float s) const { return { x * s, y * s, z * s }; }
    float dot(Vec3 b) const { return x * b.x + y * b.y + z * b.z; }
};

float responseDbAt(const Band& band, float sample)
{
    const auto offset = band.measuredPosition.value_or(band.position) - band.position;
    const auto index = std::clamp(sample + offset * (columns - 1), 0.0f, float(columns - 1));
    const auto i = std::min(static_cast<int>(index), columns - 2);
    return std::lerp(band.responseDb[i], band.responseDb[i + 1], index - i);
}

float bandHeightAt(const Band& band, float sample)
{
    return responseY(responseDbAt(band, sample));
}

Vec3 markerPoint(const Band& band, float depth)
{
    return { worldX(band.position), bandHeightAt(band, band.position * (columns - 1)), worldZ(depth) };
}

// Include the exact handle frequency between grid samples. This keeps the
// visible line and hit-test path on the diamond even on very narrow peaks.
Vec3 bandTracePoint(const Band& band, int i, float z)
{
    const auto handle = band.position * (columns - 1);
    const auto insertion = std::min(columns - 1, static_cast<int>(handle) + 1);
    if (i == insertion) return { worldX(band.position), bandHeightAt(band, handle), z };
    const auto sample = i - int(i > insertion);
    return { worldX(sampleX(sample)), bandHeightAt(band, float(sample)), z };
}

Vec3 rgb(juce::Colour c) { return { c.getFloatRed(), c.getFloatGreen(), c.getFloatBlue() }; }
Vec3 mix(Vec3 a, Vec3 b, float t) { return a * (1.0f - t) + b * t; }

struct Palette
{
    juce::Colour background { 0xff100e17u };
    juce::Colour grid { 0xff645977u };
    juce::Colour spectrum { 0xff71d8c8u };

    bool operator==(const Palette& other) const
    {
        return background == other.background && grid == other.grid && spectrum == other.spectrum;
    }
};

struct Vertex
{
    Vec3 point;
    Vec3 colour;
    float opacity = 1.0f;
};

void appendQuad(std::vector<Vertex>& vertices, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 ink)
{
    vertices.insert(vertices.end(), { { a, ink }, { b, ink }, { c, ink }, { a, ink }, { c, ink }, { d, ink } });
}

template <typename PointAt, typename AlphaAt>
void appendResponseTrace(std::vector<Vertex>& vertices, const PointAt& point, int count, Vec3 ink,
                         const AlphaAt& alphaAt, float halfThickness = responseTraceHalfWidth)
{
    if (count < 2)
        return;

    const auto offset = [&](int i) -> Vec3
    {
        const auto a = point(std::max(i - 1, 0)), b = point(std::min(i + 1, count - 1));
        const auto dx = b.x - a.x, dy = b.y - a.y;
        const auto length = std::hypot(dx, dy);
        const auto scale = length > 0.0f ? halfThickness / length : 0.0f;
        return { -dy * scale, dx * scale, 0.0f };
    };
    auto a = point(0), n = offset(0);
    for (int i = 1; i < count; ++i)
    {
        const auto b = point(i), m = offset(i);
        const auto alphaA = alphaAt(i - 1), alphaB = alphaAt(i);
        const Vertex av{a + n, ink, alphaA}, bv{a + n * -1.0f, ink, alphaA};
        const Vertex cv{b + m * -1.0f, ink, alphaB}, dv{b + m, ink, alphaB};
        vertices.insert(vertices.end(), { av, bv, cv, av, cv, dv });
        a = b;
        n = m;
    }
}

struct Mesh
{
    GLuint vao = 0, vbo = 0, ebo = 0;
    GLsizei count = 0, indexCount = 0;
    int indexedRows = 0, indexedColumns = 0;

    void create(GLuint position, GLuint colour)
    {
        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &vbo);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glVertexAttribPointer(position, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                              reinterpret_cast<const void*>(offsetof(Vertex, point)));
        glVertexAttribPointer(colour, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                              reinterpret_cast<const void*>(offsetof(Vertex, colour)));
        glEnableVertexAttribArray(position);
        glEnableVertexAttribArray(colour);

        glBindVertexArray(0);
    }

    void upload(const std::vector<Vertex>& vertices, GLenum usage = GL_DYNAMIC_DRAW)
    {
        count = static_cast<GLsizei>(vertices.size());
        if (count != 0)
        {
            glBindBuffer(GL_ARRAY_BUFFER, vbo);
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(Vertex)),
                         vertices.data(), usage);
        }
    }

    void indexGrid(int rows, int width = columns)
    {
        if (rows == indexedRows && width == indexedColumns)
            return;

        std::vector<GLuint> indices;
        indices.reserve((rows - 1) * (width - 1) * 6);
        for (int row = 0; row < rows - 1; ++row)
            for (int i = 0; i < width - 1; ++i)
            {
                const auto a = static_cast<GLuint>(row * width + i);
                const auto b = a + 1, c = a + width, d = c + 1;
                indices.insert(indices.end(), { a, c, b, b, c, d });
            }

        indexedRows = rows;
        indexedColumns = width;
        uploadIndices(indices, GL_STATIC_DRAW);
    }

    void uploadIndices(const std::vector<GLuint>& indices, GLenum usage)
    {
        indexCount = static_cast<GLsizei>(indices.size());
        if (ebo == 0)
            glGenBuffers(1, &ebo);
        glBindVertexArray(vao);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(GLuint)),
                     indices.data(), usage);
        glBindVertexArray(0);
    }

    void draw(GLenum primitive) const
    {
        if (count != 0)
        {
            glBindVertexArray(vao);
            if (ebo != 0)
                glDrawElements(primitive, indexCount, GL_UNSIGNED_INT, nullptr);
            else
                glDrawArrays(primitive, 0, count);
        }
    }


    void release()
    {
        if (vao != 0) glDeleteVertexArrays(1, &vao);
        if (vbo != 0) glDeleteBuffers(1, &vbo);
        if (ebo != 0) glDeleteBuffers(1, &ebo);
        *this = {};
    }
};

using CameraView = SpatialEqView::CameraView;
constexpr auto topPitch = juce::MathConstants<float>::halfPi;

struct SnapRange
{
    float enter, leave, blendEnd;

    float perspectiveAt(float angle) const
    {
        const auto t = std::clamp((angle - enter) / (blendEnd - enter), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }
};

constexpr SnapRange frontSnap { 0.16f, 0.21f, 0.50f };
constexpr SnapRange topSnap { 0.12f, 0.17f, 0.48f };

struct Camera
{
    CameraView view = CameraView::threeD;
    float yaw = 0.23f;
    float pitch = 0.49f;
    float zoom = maxCameraZoom;

    float perspectiveAmount() const
    {
        if (view != CameraView::threeD)
            return 0.0f;
        return std::min(frontSnap.perspectiveAt(std::hypot(yaw, pitch)),
                        topSnap.perspectiveAt(topPitch - pitch));
    }

    std::array<float, 16> matrix(juce::Point<float> screen) const
    {
        const auto aspect = screen.x / screen.y;
        constexpr float distance = 8.7f, nearPlane = 0.5f, farPlane = 24.0f;
        const auto perspective = perspectiveAmount();
        const bool alignTop = view == CameraView::top
                           || (view == CameraView::threeD && topPitch - pitch < topSnap.blendEnd);
        const auto viewYaw = yaw * perspective;
        const auto tilt = (alignTop ? topPitch - pitch : pitch) * perspective;
        const auto cy = std::cos(viewYaw), sy = std::sin(viewYaw);
        const auto ct = std::cos(tilt), st = std::sin(tilt);
        const auto cp = alignTop ? st : ct, sp = alignTop ? ct : st;
        const Vec3 right { cy, 0.0f, -sy }, up { -sy * sp, cp, -cy * sp }, back { sy * cp, sp, cy * cp };
        const Vec3 pivot { 0.0f, alignTop ? -0.22f * perspective : -0.22f, 0.0f };

        // Normalize perspective clip-W to 1 at the pivot before blending it with orthographic.
        // Both rendering and pointer projection use this same homogeneous transform.
        const auto orthoY = zoom / std::max(2.28f, 4.0f / aspect);
        const auto perspectiveY = zoom / std::max(2.28f, 3.24f / aspect);
        const auto py = std::lerp(orthoY, perspectiveY, perspective);
        const auto px = py / aspect;
        const auto dw = -perspective / distance;
        const auto nearW = std::lerp(1.0f, nearPlane / distance, perspective);
        const auto farW = std::lerp(1.0f, farPlane / distance, perspective);
        const auto dz = -(farW + nearW) / (farPlane - nearPlane);
        const auto zAtPivot = -nearW + dz * (nearPlane - distance);
        return { px * right.x, py * up.x, dz * back.x, dw * back.x,
                 px * right.y, py * up.y, dz * back.y, dw * back.y,
                 px * right.z, py * up.z, dz * back.z, dw * back.z,
                 -px * right.dot(pivot), -py * up.dot(pivot),
                 zAtPivot - dz * back.dot(pivot), 1.0f - dw * back.dot(pivot) };
    }
};

struct PlotProjection
{
    juce::Point<float> size;
    std::array<float, 16> matrix;

    float clipW(Vec3 point) const
    {
        return matrix[3] * point.x + matrix[7] * point.y + matrix[11] * point.z + matrix[15];
    }

    juce::Point<float> project(Vec3 point) const
    {
        const auto w = clipW(point);
        const auto x = (matrix[0] * point.x + matrix[4] * point.y + matrix[8] * point.z + matrix[12]) / w;
        const auto y = (matrix[1] * point.x + matrix[5] * point.y + matrix[9] * point.z + matrix[13]) / w;
        return { (x + 1.0f) * 0.5f * size.x, (1.0f - y) * 0.5f * size.y };
    }

    float depth(Vec3 point) const
    {
        return (matrix[2] * point.x + matrix[6] * point.y + matrix[10] * point.z + matrix[14]) / clipW(point);
    }

    Vec3 unprojectTop(juce::Point<float> pixel, float y) const
    {
        // Top's rays run along Y, so intersect a fixed-gain plane instead of a fixed-depth plane.
        return { (2.0f * pixel.x / size.x - 1.0f) / matrix[0], y,
                 (1.0f - 2.0f * pixel.y / size.y) / matrix[9] };
    }

    std::optional<Vec3> unproject(juce::Point<float> pixel, float z) const
    {
        const auto x = 2.0f * pixel.x / size.x - 1.0f;
        const auto y = 1.0f - 2.0f * pixel.y / size.y;
        // At fixed Z, clipX = x * clipW and clipY = y * clipW form a 2x2 system.
        const auto w = matrix[11] * z + matrix[15];
        const auto a = matrix[0] - x * matrix[3], b = matrix[4] - x * matrix[7];
        const auto c = matrix[1] - y * matrix[3], d = matrix[5] - y * matrix[7];
        const auto u = x * w - matrix[8] * z - matrix[12];
        const auto v = y * w - matrix[9] * z - matrix[13];
        const auto det = a * d - b * c;
        if (std::abs(det) < 1.0e-5f)
            return {};
        const Vec3 point { (d * u - b * v) / det, (a * v - c * u) / det, z };
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || clipW(point) <= 0.0f)
            return {};
        return point;
    }
};

#if JUCE_OPENGL_ES
constexpr auto shaderHeader = "#version 300 es\nprecision highp float;\nprecision highp int;\n";
#else
constexpr auto shaderHeader = "#version 150\n";
#endif

constexpr auto vertexShader = R"glsl(
    in vec3 aPoint;
    in vec4 aColour;
    uniform mat4 uCamera;
    out vec4 vColour;
    out float vWorldZ;
    void main()
    {
        vColour = aColour;
        vWorldZ = aPoint.z;
        gl_Position = uCamera * vec4(aPoint, 1.0);
    }
)glsl";

constexpr auto fragmentShader = R"glsl(
    in vec4 vColour;
    in float vWorldZ;
    uniform vec2 uSpectrumSlices; // front Z, slice spacing (zero for other meshes)
    out vec4 fragColour;

    void main()
    {
        fragColour = vColour;
        // Shade the profiles on the fill itself so they cannot fight it for depth.
        if (uSpectrumSlices.y > 0.0)
        {
            float spectrumFillAlpha = 0.245 * vColour.a;
            fragColour.a = spectrumFillAlpha;
            float fromFront = uSpectrumSlices.x - vWorldZ;
            float slice = fromFront / uSpectrumSlices.y;
            float footprint = max(fwidth(slice), 0.0001);

            float nearest = floor(slice + 0.5);
            if (nearest >= 1.0 && nearest * uSpectrumSlices.y < 2.0 * uSpectrumSlices.x - 0.0001)
            {
                float coverage = 1.0 - smoothstep(0.0, footprint, abs(slice - nearest));
                coverage *= 1.0 - smoothstep(0.30, 0.60, footprint);
                float lineAlpha = min(0.18, 0.48 * vColour.a) * coverage;
                float fillAlpha = spectrumFillAlpha * (1.0 - lineAlpha);
                float combinedAlpha = lineAlpha + fillAlpha;
                vec3 lineInk = mix(vColour.rgb, vec3(1.0), 0.55);
                if (combinedAlpha > 0.0)
                    fragColour = vec4((lineInk * lineAlpha + vColour.rgb * fillAlpha) / combinedAlpha,
                                      combinedAlpha);
            }
        }
        if (fragColour.a <= 0.0) discard;
    }
)glsl";
}

class SpatialEqView::Renderer final : private juce::OpenGLRenderer,
                                      private juce::Timer,
                                      private juce::ComponentMovementWatcher
                                     #if JUCE_WINDOWS
                                      , private juce::AsyncUpdater
                                     #endif
{
public:
    explicit Renderer(SpatialEqView& view) : juce::ComponentMovementWatcher(&view), owner(view)
    {
        context.setRenderer(this);
        context.setOpenGLVersionRequired(juce::OpenGLContext::openGL3_2);
        context.setPixelFormat(juce::OpenGLPixelFormat(8, 8, 24, 0));
        context.setComponentPaintingEnabled(false);
        context.setContinuousRepainting(false);
    }

    ~Renderer() override
    {
       #if JUCE_WINDOWS
        cancelPendingUpdate();
       #endif
        stopScheduling();
        context.detach();
        context.setRenderer(nullptr);
    }

    void attach()
    {
       #if JUCE_WINDOWS
        context.attachTo(nativeSurface ? *nativeSurface : owner);
       #else
        context.attachTo(owner);
       #endif
    }

    juce::Colour background() const { return ui.palette.background; }

   #if JUCE_WINDOWS
    void resizeNativeSurface()
    {
        if (nativeSurface)
            nativeSurface->setBounds(owner.getLocalBounds());
    }

    void prepareRoutingPreviewPaint()
    {
        if (routingResumePending)
        {
            // Let the parent finish painting the card at its release bounds
            // before a new native child can cover any of it.
            triggerAsyncUpdate();
        }
        else if (!owner.routingDragActive && owner.routingDragPreview.isValid())
        {
            // JUCE shows the Windows child asynchronously after its first swap.
            // A completed GL draw alone is not enough to discard the underlay.
            if (const auto hwnd = renderedSurface.load(std::memory_order_relaxed); hwnd != nullptr && IsWindowVisible(hwnd))
                owner.routingDragPreview = {};
        }
    }

    juce::Image suspendForRoutingDrag()
    {
        cancelPendingUpdate();
        routingResumePending = false;
        juce::Image snapshot;
        if (context.isAttached())
        {
            // Read back once, before the card moves. Subsequent drag frames are
            // painted by JUCE together with the card, not by a separate HWND.
            context.executeOnGLThread([this, &snapshot](juce::OpenGLContext&)
            {
                GLint viewport[4]{};
                glGetIntegerv(GL_VIEWPORT, viewport);
                const int width = viewport[2], height = viewport[3];
                if (width <= 0 || height <= 0 || program == nullptr)
                    return;

                if (!drawOpenGLFrame())
                    return;
                std::vector<std::uint8_t> pixels(size_t(width) * size_t(height) * 4);
                glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
                if (glGetError() != GL_NO_ERROR)
                    return;

                snapshot = juce::Image(juce::Image::ARGB, width, height, false, juce::SoftwareImageType{});
                const juce::Image::BitmapData bitmap(snapshot, juce::Image::BitmapData::writeOnly);
                for (int y = 0; y < height; ++y)
                {
                    const auto* src = pixels.data() + size_t(height - 1 - y) * size_t(width) * 4;
                    auto* dst = reinterpret_cast<juce::PixelARGB*>(bitmap.getLinePointer(y));
                    for (int x = 0; x < width; ++x, src += 4)
                        dst[x].setARGB(255, src[2], src[1], src[0]);
                }
            }, true);
        }
        context.detach();
        stopScheduling();
        return snapshot;
    }

    void resumeAfterRoutingDrag() { routingResumePending = true; }
   #endif

    void setBands(const std::vector<Band>& bands)
    {
        const auto& old = *ui.bands;
        auto next = std::make_shared<std::vector<Band>>(bands);
        bool visualsChanged = next->size() != old.size();
        bool targetsChanged = visualsChanged;
        bool motionChanged = visualsChanged;
        for (std::size_t i = 0; i < next->size(); ++i)
        {
            auto& band = (*next)[i];
            band.position = unit(band.position, 0.5f);
            band.depth = unit(band.depth);
            band.colour = band.colour.withAlpha(1.0f);
            if (band.measuredPosition) band.measuredPosition = unit(*band.measuredPosition, band.position);
            for (auto& db : band.responseDb)
                db = finiteOr(db);
            if (band.motion)
            {
                band.motion->position = unit(band.motion->position, band.position);
                band.motion->validSamples = std::clamp(band.motion->validSamples, 0, columns);
                for (auto& db : band.motion->responseDb)
                    db = finiteOr(db);
            }

            if (i < old.size())
            {
                visualsChanged |= band.position != old[i].position || band.colour != old[i].colour
                                  || band.responseDb != old[i].responseDb || band.slot != old[i].slot
                                  || band.measuredPosition != old[i].measuredPosition;
                targetsChanged |= band.depth != old[i].depth || band.slot != old[i].slot;
                motionChanged |= band.motion != old[i].motion;
            }
        }


        if (!visualsChanged && !targetsChanged && !motionChanged)
            return;

        std::vector<float> depths(next->size());
        for (std::size_t i = 0; i < next->size(); ++i)
        {
            const auto& band = (*next)[i];
            if (band.slot < 0)
                depths[i] = i < old.size() ? ui.depths[i] : band.depth;
            else
            {
                const auto previous = std::find_if(old.begin(), old.end(), [&](const Band& b) { return b.slot == band.slot; });
                depths[i] = previous == old.end() ? band.depth : ui.depths[static_cast<std::size_t>(previous - old.begin())];
            }
        }
        ui.depths = std::move(depths);
        ui.bands = std::move(next);


        if (visualsChanged) ++ui.bandVersion;
        if (motionChanged) ++ui.motionVersion;
        if (visualsChanged || motionChanged) requestFrame();
        if (targetsChanged)
            updateDepthMotion();
    }

    void setSpectrum(const Samples& level)
    {
        Samples nextLevel{};
        for (int i = 0; i < columns; ++i)
            nextLevel[i] = unit(level[i]);
        if (ui.spectrum != nextLevel)
        {
            ui.spectrum = nextLevel;
            ++ui.spectrumVersion;
            requestFrame();
        }
    }

    void setSpectrumSliceSpacing(float spacing)
    {
        spacing = std::clamp(finiteOr(spacing, defaultSpectrumSliceSpacing), 0.025f, 0.25f);
        if (ui.spectrumSliceSpacing != spacing)
        {
            ui.spectrumSliceSpacing = spacing;
            requestFrame();
        }
    }


    void setReferenceStyle(bool enabled)
    {
        if (ui.referenceStyle != enabled)
        {
            ui.referenceStyle = enabled;
            requestFrame();
        }
    }

    void setPalette(Palette palette)
    {
        if (!(ui.palette == palette))
        {
            ui.palette = palette;
            ++ui.paletteVersion;
            requestFrame();
        }
    }

    void setBandDepthColours(juce::Colour front, juce::Colour back)
    {
        const std::array colours { front.withAlpha(1.0f), back.withAlpha(1.0f) };
        if (ui.bandDepthColours != colours)
        {
            ui.bandDepthColours = colours;
            ++ui.bandVersion;
            requestFrame();
        }
    }

    void setAllowHighRefreshRate(bool allow)
    {
        if (allowHighRefreshRate != allow)
        {
            allowHighRefreshRate = allow;
            nextDisplayDeadline.reset();
        }
    }

    void setDeltaColours(juce::Colour boost, juce::Colour cut)
    {
        const std::array colours { boost.withAlpha(1.0f), cut.withAlpha(1.0f) };
        if (ui.deltaColours != colours)
        {
            ui.deltaColours = colours;
            ++ui.paletteVersion;
            requestFrame();
        }
    }

    std::size_t bandCount() const { return ui.bands->size(); }
    bool sameBandOrder(const std::vector<Band>& bands) const
    {
        return bands.size() == bandCount() && std::equal(bands.begin(), bands.end(), ui.bands->begin(),
            [](const Band& a, const Band& b) { return a.slot == b.slot; });
    }

    void setSelectedBand(int index)
    {
        if (index != ui.selectedBand)
        {
            ui.selectedBand = index;
            requestFrame();
        }
    }

    struct MarkerHit
    {
        int index;
        juce::Point<float> centre;
        float z;
    };

    std::optional<MarkerHit> hitMarker(juce::Point<float> pixel) const
    {
        const auto projection = plotProjection();
        if (!projection || !owner.getLocalBounds().toFloat().contains(pixel))
            return {};

        std::optional<MarkerHit> hit;
        const auto screen = screenSize();
        const auto local = projection->size;
        float bestDistance = 0.0f, bestDepth = 0.0f;
        bool bestInside = false;
        for (std::size_t i = 0; i < bandCount(); ++i)
        {
            const auto index = static_cast<int>(i);
            const auto point = markerPoint((*ui.bands)[i], ui.depths[i]);
            const auto centre = projection->project(point);
            const auto delta = pixel - centre;
            const juce::Point<float> offset{delta.x * screen.x / local.x, delta.y * screen.y / local.y};
            const auto distance = offset.x * offset.x + offset.y * offset.y;
            const auto radius = ui.selectedBand == index ? selectedMarkerRadius : markerRadius;
            const bool inside = std::abs(offset.x) + std::abs(offset.y) <= radius;
            if (!inside && distance > radius * radius)
                continue;

            // Prefer a visible diamond to hit slop. The whole diamond has its centre's depth.
            const auto depth = projection->depth(point);
            if (hit && (bestInside != inside ? bestInside
                       : !inside && distance != bestDistance ? bestDistance < distance
                       : bestDepth < depth))
                continue;

            hit = MarkerHit { index, centre, point.z };
            bestDistance = distance;
            bestDepth = depth;
            bestInside = inside;
        }
        return hit;
    }

    std::optional<TraceAdd> hitResponseTrace(juce::Point<float> pixel) const
    {
        const auto projection = plotProjection();
        const auto bounds = owner.getLocalBounds().toFloat();
        if (!projection || !bounds.contains(pixel))
            return {};

        constexpr float hitRadius = 5.0f;
        constexpr float overlapRadiusSquared = 1.0f;
        std::optional<TraceAdd> hit;
        float bestDistance = 0.0f, bestDepth = 0.0f;
        for (std::size_t i = 0; i < bandCount(); ++i)
        {
            const auto& band = (*ui.bands)[i];
            const auto z = worldZ(ui.depths[i]);
            std::optional<Vec3> closest;
            auto distance = hitRadius * hitRadius;
            auto a = bandTracePoint(band, 0, z);
            auto start = projection->project(a);
            for (int j = 1; j <= columns; ++j)
            {
                const auto b = bandTracePoint(band, j, z);
                const auto end = projection->project(b);
                const auto segment = end - start;
                const auto offset = pixel - start;
                const auto lengthSquared = segment.x * segment.x + segment.y * segment.y;
                const auto screenT = lengthSquared > 0.0f
                    ? unit((offset.x * segment.x + offset.y * segment.y) / lengthSquared) : 0.0f;
                const auto centre = start + segment * screenT;
                const auto delta = pixel - centre;
                const auto d = delta.x * delta.x + delta.y * delta.y;
                if (d <= distance && bounds.contains(centre))
                {
                    // Screen-space interpolation needs clip-W correction before recovering frequency and gain.
                    const auto wa = projection->clipW(a), wb = projection->clipW(b);
                    const auto t = screenT * wa / std::lerp(wb, wa, screenT);
                    const auto point = mix(a, b, t);
                    if (std::abs(projection->depth(point)) <= 1.0f)
                    {
                        closest = point;
                        distance = d;
                    }
                }
                a = b;
                start = end;
            }
            if (!closest)
                continue;

            // Overlapping strokes follow the renderer's depth order (later wins at equal depth).
            // In hit slop, prefer the nearest trace rather than a nearby trace in front of it.
            const auto depth = projection->depth(*closest);
            const bool overlap = std::max(distance, bestDistance) <= overlapRadiusSquared;
            if (hit && (overlap || distance == bestDistance ? depth > bestDepth : distance > bestDistance))
                continue;

            hit = TraceAdd { positionAt(closest->x), gainAt(closest->y), band.depth };
            bestDistance = distance;
            bestDepth = depth;
        }
        return hit;
    }

    std::optional<Vec3> pointOnPlane(juce::Point<float> pixel, float z) const
    {
        if (const auto projection = plotProjection())
            return projection->unproject(pixel, z);
        return {};
    }

    std::optional<Vec3> pointInTopPlane(juce::Point<float> pixel) const
    {
        if (const auto projection = plotProjection())
            return projection->unprojectTop(pixel, 0.0f);
        return {};
    }

    std::optional<Vec3> pointInPlot(juce::Point<float> pixel) const
    {
        if (!owner.getLocalBounds().toFloat().contains(pixel))
            return {};
        if (cameraView() == CameraView::top)
        {
            const auto point = pointInTopPlane(pixel);
            if (point && std::abs(point->x) <= halfWidth && std::abs(point->z) <= halfDepth)
                return point;
            return {};
        }
        const auto point = pointOnPlane(pixel, worldZ(0.0f));
        if (point && std::abs(point->x) <= halfWidth && std::abs(point->y) <= responseY(dbLimit))
            return point;
        return {};
    }

    CameraView cameraView() const { return ui.camera.view; }

    bool setCameraView(CameraView view)
    {
        if (view == CameraView::threeD && cameraView() != CameraView::threeD)
        {
            // The button should restore a clearly perspective pose, not the last near-snap pose.
            auto restored = ui.camera;
            restored.view = view;
            if (restored.perspectiveAmount() < 0.5f)
            {
                ui.camera.yaw = Camera{}.yaw;
                ui.camera.pitch = Camera{}.pitch;
            }
        }
        return switchCameraView(view);
    }

    void beginOrbit()
    {
        if (cameraView() == CameraView::threeD)
            orbitPose = { ui.camera.yaw, ui.camera.pitch };
        else
            orbitPose = { 0.0f, cameraView() == CameraView::top ? topPitch : 0.0f };
        lastOrbitOffset = {};
    }

    bool orbit(juce::Point<int> offset)
    {
        const auto delta = (offset - lastOrbitOffset).toFloat();
        lastOrbitOffset = offset;
        constexpr float radiansPerPixel = 0.007f;
        const auto mode = cameraView();
        // Accumulate clamped deltas so reversing at a pole doesn't have to undo overshoot.
        if (mode != CameraView::top)
            orbitPose.x = std::clamp(orbitPose.x - radiansPerPixel * delta.x, -0.95f, 0.95f);
        orbitPose.y = std::clamp(orbitPose.y + radiansPerPixel * delta.y, 0.0f, topPitch);
        const auto frontAngle = std::hypot(orbitPose.x, orbitPose.y);
        const auto topAngle = topPitch - orbitPose.y;
        if ((mode == CameraView::front && frontAngle < frontSnap.leave)
            || (mode == CameraView::top && topAngle < topSnap.leave))
            return false;
        if (mode == CameraView::threeD)
        {
            if (frontAngle <= frontSnap.enter)
            {
                orbitPose = {};
                return switchCameraView(CameraView::front);
            }
            if (topAngle <= topSnap.enter)
            {
                orbitPose = { 0.0f, topPitch };
                return switchCameraView(CameraView::top);
            }
        }

        const auto changedPose = orbitPose.x != ui.camera.yaw || orbitPose.y != ui.camera.pitch;
        ui.camera.yaw = orbitPose.x;
        ui.camera.pitch = orbitPose.y;
        if (switchCameraView(CameraView::threeD))
            return true;
        if (changedPose)
            requestFrame();
        return false;
    }

    void zoom(float delta)
    {
        const auto next = std::clamp(ui.camera.zoom + delta * 0.5f, 1.0f, maxCameraZoom);
        if (next != ui.camera.zoom)
        {
            ui.camera.zoom = next;
            requestFrame();
        }
    }

    bool orbiting = false;

private:
    juce::Point<float> orbitPose;
    juce::Point<int> lastOrbitOffset;

    bool switchCameraView(CameraView view)
    {
        if (view == cameraView())
            return false;
        if (view == CameraView::top || cameraView() == CameraView::top)
            ++ui.bandVersion; // Rebuild the traces and handles for the new plot plane.
        ui.camera.view = view;
        requestFrame();
        return true;
    }

    juce::Point<float> screenSize() const
    {
        const auto bounds = owner.getScreenBounds();
        return {float(std::max(1, bounds.getWidth())), float(std::max(1, bounds.getHeight()))};
    }

    std::optional<PlotProjection> plotProjection() const
    {
        const auto size = owner.getLocalBounds().getBottomRight().toFloat();
        if (size.x <= 0.0f || size.y <= 0.0f)
            return {};
        return PlotProjection { size, ui.camera.matrix(screenSize()) };
    }

    struct Frame
    {
        std::shared_ptr<const std::vector<Band>> bands = std::make_shared<const std::vector<Band>>();
        std::vector<float> depths;
        Samples spectrum{};
        Palette palette;
        std::optional<std::array<juce::Colour, 2>> bandDepthColours, deltaColours;
        Camera camera;
        int selectedBand = -1;
        float spectrumSliceSpacing = defaultSpectrumSliceSpacing, displayScale = 1.0f;
        bool referenceStyle = false;
        std::uint64_t bandVersion = 1, spectrumVersion = 1, paletteVersion = 1, motionVersion = 1;

        juce::Colour bandColour(std::size_t index) const
        {
            if (bandDepthColours)
                return (*bandDepthColours)[0].interpolatedWith((*bandDepthColours)[1], depths[index]);
            return (*bands)[index].colour;
        }
    };

    static constexpr int watchdogMs = 50;
    static constexpr int fallbackMs = 17;
    static constexpr double cappedInterval = 1.0 / 100.0;

    bool hasWork() const { return dirty || depthMoving; }
    bool canSchedule() const
    {
       #if JUCE_WINDOWS
        if (owner.routingDragActive || routingResumePending)
            return false;
       #endif
        return owner.isShowing() && !owner.getLocalBounds().isEmpty();
    }

    void requestFrame()
    {
        dirty = true;
        refreshScheduling();
    }

    void refreshScheduling()
    {
        if (!canSchedule())
        {
            stopScheduling();
            return;
        }
        if (hasWork() && !vblank)
        {
            lastVBlankArrival = Clock::now();
            vblank.emplace(&owner, [this](double timestamp) { onVBlank(timestamp); });
            startTimer(watchdogMs);
        }
    }

    void stopScheduling()
    {
        stopTimer();
        vblank.reset();
        usingFallback = false;
        lastDisplayTimestamp.reset();
        nextDisplayDeadline.reset();
    }

    void componentMovedOrResized(bool, bool) override { requestFrame(); }
    void componentPeerChanged() override { requestFrame(); }
    void componentVisibilityChanged() override { refreshScheduling(); }
    void componentMovedOrResized(juce::Component& changed, bool moved, bool resized) override
    {
        juce::ComponentMovementWatcher::componentMovedOrResized(changed, moved, resized);
        if ((!moved && !resized) || &changed == owner.getTopLevelComponent())
            requestFrame();
    }
    using juce::ComponentMovementWatcher::componentVisibilityChanged;

    void onVBlank(double timestamp)
    {
        if (!std::isfinite(timestamp) || (lastDisplayTimestamp && timestamp == *lastDisplayTimestamp))
            return;
        if (lastDisplayTimestamp && timestamp < *lastDisplayTimestamp)
            nextDisplayDeadline.reset();
        lastDisplayTimestamp = timestamp;
        const auto now = Clock::now();
        lastVBlankArrival = now;

        if (usingFallback)
        {
            usingFallback = false;
            nextDisplayDeadline.reset();
            startTimer(watchdogMs);
        }
        if (!hasWork() || !canSchedule())
            return;

        if (!allowHighRefreshRate)
        {
            // Carry the deadline between display ticks to skip only the surplus ticks.
            // Do not make up missed frames after a stall.
            constexpr double timestampSlack = 0.00025;
            if (nextDisplayDeadline && timestamp + timestampSlack < *nextDisplayDeadline)
                return;
            const auto next = nextDisplayDeadline.value_or(timestamp) + cappedInterval;
            nextDisplayDeadline = next > timestamp ? next : timestamp + cappedInterval;
        }
        submitFrame(now);
    }

    void timerCallback() override
    {
        // Unregister outside the peer's VBlank listener dispatch.
        if (!hasWork() || !canSchedule())
        {
            stopScheduling();
            return;
        }
        const auto now = Clock::now();
        if (!usingFallback && now - lastVBlankArrival >= std::chrono::milliseconds(watchdogMs))
        {
            usingFallback = true;
            startTimer(fallbackMs);
        }
        if (usingFallback)
            submitFrame(now);
    }

   #if JUCE_WINDOWS
    void handleAsyncUpdate() override
    {
        if (!routingResumePending || !owner.isShowing() || owner.getLocalBounds().isEmpty())
            return;

        routingResumePending = false;
        if (!nativeSurface)
        {
            // Attaching GL replaces the target's JUCE paint with a cached image.
            // Use a non-opaque child so the owner keeps painting the underlay.
            nativeSurface.emplace();
            nativeSurface->setInterceptsMouseClicks(false, false);
            resizeNativeSurface();
            owner.addAndMakeVisible(*nativeSurface);
        }
        // The attachment can render before our next scheduled frame.
        publishFrame();
        attach();
        requestFrame();
    }
   #endif

    void publishFrame()
    {
        if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(owner.getScreenBounds()))
            ui.displayScale = static_cast<float>(display->scale);
        const juce::ScopedLock lock(frameLock);
        pending = ui;
    }

    void submitFrame(Clock::time_point now)
    {
        if (depthMoving)
            advanceDepth(now);
        if (!dirty)
            return;

        publishFrame();
        dirty = false;
        if (context.isAttached())
            context.triggerRepaint();
        else
            owner.repaint();
    }

    void updateDepthMotion()
    {
        for (std::size_t i = 0; i < ui.depths.size(); ++i)
        {
            if (ui.depths[i] != (*ui.bands)[i].depth)
            {
                if (!depthMoving)
                    lastDepthTick = Clock::now();
                depthMoving = true;
                refreshScheduling();
                return;
            }
        }
        depthMoving = false;
    }

    void advanceDepth(Clock::time_point now)
    {
        const auto elapsed = std::chrono::duration<float>(now - lastDepthTick).count();
        lastDepthTick = now;
        const auto amount = -std::expm1(-elapsed / 0.085f);
        bool changed = false;
        depthMoving = false;
        for (std::size_t i = 0; i < ui.depths.size(); ++i)
        {
            auto& z = ui.depths[i];
            const auto target = (*ui.bands)[i].depth;
            if (z == target)
                continue;
            auto next = mix(z, target, amount);
            if (std::abs(next - target) < 0.00025f)
                next = target;
            changed |= next != z;
            depthMoving |= next != target;
            z = next;
        }
        if (changed)
        {
            ++ui.bandVersion;

            dirty = true;
        }
    }

    void newOpenGLContextCreated() override
    {
        if (glGenVertexArrays == nullptr || glBindVertexArray == nullptr)
        {
            juce::Logger::writeToLog("SpatialEqView: OpenGL vertex arrays are unavailable");
            return;
        }

        auto p = std::make_unique<juce::OpenGLShaderProgram>(context);
        if (!p->addVertexShader(juce::String(shaderHeader) + vertexShader)
            || !p->addFragmentShader(juce::String(shaderHeader) + fragmentShader) || !p->link())
        {
            juce::Logger::writeToLog("SpatialEqView: " + p->getLastError());
            return;
        }
        const auto pos = glGetAttribLocation(p->getProgramID(), "aPoint");
        const auto colour = glGetAttribLocation(p->getProgramID(), "aColour");
        if (pos < 0 || colour < 0)
            return;
        cameraUniform = p->getUniformIDFromName("uCamera");
        spectrumSlicesUniform = p->getUniformIDFromName("uSpectrumSlices");


        program = std::move(p);

        grid.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        outlines.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        motionOutlines.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        markers.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        relief.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        spectrum.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        spectrum.indexGrid(2);
        spectrumFront.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        spectrumDeltas.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        spectrumDeltaCrests.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        frontSpectrumDelta.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        seenBand = seenSpectrum = seenPalette = seenMotion = 0;
        seenReferenceStyle = false;
        seenOutlineSize = {};
    }

    void openGLContextClosing() override
    {
       #if JUCE_WINDOWS
        renderedSurface.store(nullptr, std::memory_order_relaxed);
       #endif
        grid.release();
        outlines.release();
        motionOutlines.release();
        markers.release();
        spectrum.release();
        spectrumFront.release();
        spectrumDeltas.release();
        spectrumDeltaCrests.release();
        frontSpectrumDelta.release();
        relief.release();
        program.reset();
    }

    void renderOpenGL() override
    {
       #if JUCE_WINDOWS
        if (drawOpenGLFrame() && renderedSurface.load(std::memory_order_relaxed) == nullptr)
            renderedSurface.store(WindowFromDC(wglGetCurrentDC()), std::memory_order_relaxed);
       #else
        drawOpenGLFrame();
       #endif
    }

    bool drawOpenGLFrame()
    {
        {
            const juce::ScopedLock lock(frameLock);
            frame = pending;
        }
        GLint viewport[4]{};
        glGetIntegerv(GL_VIEWPORT, viewport);
        if (viewport[2] <= 0 || viewport[3] <= 0)
            return false;

        const auto bg = rgb(frame.palette.background);
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        glClearColor(bg.x, bg.y, bg.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        if (program == nullptr)
            return false;

        const bool paletteChanged = seenPalette != frame.paletteVersion;
        const bool bandsChanged = seenBand != frame.bandVersion;
        const bool spectrumChanged = seenSpectrum != frame.spectrumVersion;
        const bool referenceBandsChanged = frame.referenceStyle && (bandsChanged || !seenReferenceStyle);
        const bool front = frame.camera.view == CameraView::front;
        const bool viewChanged = frame.camera.view != seenView;
        if (paletteChanged)
            buildGrid();
        const juce::Point<float> screen{float(viewport[2]) / frame.displayScale, float(viewport[3]) / frame.displayScale};
        const auto matrix = frame.camera.matrix(screen);
        const bool projectionChanged = matrix != seenOutlineMatrix || screen != seenOutlineSize;
        if (bandsChanged || paletteChanged || seenMotion != frame.motionVersion || projectionChanged)
            buildMotionOutlines({screen, matrix});
        if (bandsChanged || paletteChanged || seenSelectedBand != frame.selectedBand || projectionChanged)
        {
            buildOutlines({screen, matrix});
            seenOutlineMatrix = matrix;
            seenOutlineSize = screen;
        }
        if (frame.referenceStyle && (referenceBandsChanged || paletteChanged))
            buildRelief();
        if (paletteChanged || spectrumChanged)
            buildSpectrum();
        if (bandsChanged || spectrumChanged || viewChanged || paletteChanged)
        {
            if (front)
                buildFrontSpectrumDelta();
            else
                buildSpectrumDeltas();
        }
        seenView = frame.camera.view;
        seenReferenceStyle = frame.referenceStyle;
        seenBand = frame.bandVersion;
        seenMotion = frame.motionVersion;
        seenSelectedBand = frame.selectedBand;
        seenSpectrum = frame.spectrumVersion;
        seenPalette = frame.paletteVersion;

        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glLineWidth(1.0f);
        program->use();
        glUniformMatrix4fv(cameraUniform, 1, GL_FALSE, matrix.data());
        const auto drawScreenMesh = [&](const Mesh& mesh) {
            constexpr std::array<float, 16> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            glUniformMatrix4fv(cameraUniform, 1, GL_FALSE, identity.data());
            mesh.draw(GL_TRIANGLES);
            glUniformMatrix4fv(cameraUniform, 1, GL_FALSE, matrix.data());
        };
        const bool top = frame.camera.view == CameraView::top;
        grid.draw(GL_LINES);
        if (!top && !front)
            drawScreenMesh(outlines);

        // Composite the independent deltas before the input fill: its depth pass would hide valleys.
        // Leave depth untouched so the spectrum and its outlines can still draw over them.
        if (!front)
            drawDeltaFill(spectrumDeltas);

        // Bias the fills, not the outlines, at their shared edges.
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.0f, 1.0f);
        if (spectrum.count != 0)
        {
            glUniform2f(spectrumSlicesUniform, halfDepth, 2.0f * halfDepth * frame.spectrumSliceSpacing);
            drawTranslucentSurface(spectrum, GL_TRIANGLES);
            glUniform2f(spectrumSlicesUniform, 0.0f, 0.0f);
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
        if (!front)
            spectrumFront.draw(GL_LINE_STRIP);

        // The EQ relief may tint the spectrum, but its transparent edges must not cut it out.
        if (frame.referenceStyle && relief.count != 0)
        {
            glEnable(GL_POLYGON_OFFSET_FILL);
            drawTranslucentSurface(relief, GL_TRIANGLES, GL_ONE);
            glDisable(GL_POLYGON_OFFSET_FILL);
        }
        // In Top, the response traces act as depth guides over the surfaces.
        if (top && outlines.count != 0)
        {
            glClear(GL_DEPTH_BUFFER_BIT);
            drawScreenMesh(outlines);
        }
        // Ignore surface depth so the input extrusion cannot hide cut crests.
        if (!front && spectrumDeltaCrests.count != 0)
        {
            glClear(GL_DEPTH_BUFFER_BIT);
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            spectrumDeltaCrests.draw(top ? GL_LINES : GL_TRIANGLES);
            glDisable(GL_BLEND);
        }
        // Composite the Front delta over the surfaces, with the edit traces and input edge on top.
        if (front)
        {
            glClear(GL_DEPTH_BUFFER_BIT);
            drawDeltaFill(frontSpectrumDelta);
            drawScreenMesh(outlines);
            spectrumFront.draw(GL_LINE_STRIP);
        }
        if (motionOutlines.count != 0)
        {
            // Read-only traces must remain visible over the translucent relief.
            glClear(GL_DEPTH_BUFFER_BIT);
            drawScreenMesh(motionOutlines);
        }
        // Markers are UI handles: ignore scene depth but preserve depth between handles.
        if (markers.count != 0)
        {
            glClear(GL_DEPTH_BUFFER_BIT);
            drawScreenMesh(markers);
        }
        glDisable(GL_DEPTH_TEST);
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glUseProgram(0);
        return true;
    }

    static void drawDeltaFill(const Mesh& mesh)
    {
        if (mesh.count == 0)
            return;

        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        mesh.draw(GL_TRIANGLES);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    }

    static void drawTranslucentSurface(const Mesh& mesh, GLenum primitive,
                                       GLenum destinationBlend = GL_ONE_MINUS_SRC_ALPHA)
    {
        // Blend only the nearest face of this surface where slopes overlap in projection.
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        mesh.draw(primitive);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_EQUAL);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, destinationBlend, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        mesh.draw(primitive);
        glDisable(GL_BLEND);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
    }

    void buildGrid()
    {
        scratch.clear();
        const auto bg = rgb(frame.palette.background);
        const auto ink = rgb(frame.palette.grid);
        const auto minor = mix(bg, ink, 0.32f), major = mix(bg, ink, 0.60f), border = mix(bg, ink, 0.85f);
        const auto line = [this](Vec3 a, Vec3 b, Vec3 colour)
        {
            scratch.push_back({ a, colour });
            scratch.push_back({ b, colour });
        };
        for (int i = 0; i <= 16; ++i)
        {
            const auto x = worldX(static_cast<float>(i) / 16.0f);
            const auto colour = i == 0 || i == 16 ? border : (i % 4 == 0 ? major : minor);
            line({ x, floorY, halfDepth }, { x, floorY, -halfDepth }, colour);
            line({ x, floorY, halfDepth }, { x, floorY, halfDepth + (i % 4 == 0 ? 0.085f : 0.045f) }, colour);
            if (i % 4 == 0)
                line({ x, floorY, -halfDepth }, { x, dbLimit * dbScale, -halfDepth }, minor);
        }
        for (int i = 0; i <= 8; ++i)
        {
            const auto z = worldZ(static_cast<float>(i) / 8.0f);
            const auto colour = i == 0 || i == 8 ? border : (i % 2 == 0 ? major : minor);
            line({ -halfWidth, floorY, z }, { halfWidth, floorY, z }, colour);
            line({ -halfWidth - 0.065f, floorY, z }, { -halfWidth, floorY, z }, colour);
        }
        for (int i = -4; i <= 4; ++i)
        {
            const auto y = responseY(static_cast<float>(i) * 6.0f);
            const auto colour = i % 2 == 0 ? major : minor;
            line({ -halfWidth, y, -halfDepth }, { halfWidth, y, -halfDepth }, colour);
            line({ -halfWidth - (i % 2 == 0 ? 0.12f : 0.064f), y, -halfDepth },
                 { -halfWidth, y, -halfDepth }, colour);
        }
        line({ -halfWidth, 0.0f, halfDepth }, { halfWidth, 0.0f, halfDepth }, border);
        grid.upload(scratch, GL_STATIC_DRAW);
    }

    void buildMotionOutlines(const PlotProjection& projection)
    {
        scratch.clear();
        const bool top = frame.camera.view == CameraView::top;
        const auto white = Vec3{1.0f, 1.0f, 1.0f};
        for (std::size_t b = 0; b < frame.bands->size(); ++b)
        {
            const auto& motion = (*frame.bands)[b].motion;
            if (!motion || motion->validSamples < 2) continue;
            const auto z = worldZ(frame.depths[b]);
            const auto ink = mix(rgb(frame.bandColour(b)), white, .65f);
            const auto projected = [&](float position, float db) -> Vec3 {
                const Vec3 point{worldX(position), responseY(db), z};
                const auto xy = projection.project(point);
                return {xy.x, xy.y, projection.depth(point)};
            };
            if (top)
            {
                // Top looks down the gain axis: show the measured centre, not a second flat line.
                const auto index = std::clamp(motion->position * (columns - 1), 0.f, float(motion->validSamples - 1));
                const auto i = std::min(static_cast<int>(index), motion->validSamples - 2);
                const auto centre = projected(motion->position, std::lerp(motion->responseDb[i], motion->responseDb[i + 1], index - i));
                constexpr float radius = 3.f;
                appendQuad(scratch, centre + Vec3{0, -radius, 0}, centre + Vec3{radius, 0, 0},
                           centre + Vec3{0, radius, 0}, centre + Vec3{-radius, 0, 0}, ink);
            }
            else
            {
                appendResponseTrace(scratch, [&](int i) { return projected(sampleX(i), motion->responseDb[i]); },
                                    motion->validSamples, ink, [](int) { return 1.0f; }, .60f);
            }
        }
        for (auto& vertex : scratch)
        {
            vertex.point.x = 2.0f * vertex.point.x / projection.size.x - 1.0f;
            vertex.point.y = 1.0f - 2.0f * vertex.point.y / projection.size.y;
        }
        motionOutlines.upload(scratch);
    }

    void buildOutlines(const PlotProjection& projection)
    {
        scratch.clear();
        markerVertices.clear();

        const auto bg = rgb(frame.palette.background);
        const bool top = frame.camera.view == CameraView::top;
        const auto projected = [&](Vec3 world) -> Vec3 {
            const auto xy = projection.project(world);
            return {xy.x, xy.y, projection.depth(world)};
        };
        constexpr float strokeRadius = 0.7f * responseTraceHalfWidth * referencePointsPerUnit;
        for (std::size_t bandIndex = 0; bandIndex < frame.bands->size(); ++bandIndex)
        {
            const auto& band = (*frame.bands)[bandIndex];
            const auto [x, y, z] = markerPoint(band, frame.depths[bandIndex]);
            const bool selected = frame.selectedBand == static_cast<int>(bandIndex);
            const auto ink = rgb(frame.bandColour(bandIndex));
            const auto muted = mix(bg, ink, 0.58f);
            const auto centrePoint = projected({x, y, z});
            if (!top)
            {
                const auto zero = projected({x, 0.0f, z});
                const auto stem = [&](int i) { return i == 0 ? zero : centrePoint; };
                appendResponseTrace(scratch, stem, 2, mix(bg, ink, 0.40f), [](int) { return 1.0f; }, strokeRadius * .65f);
            }
            std::array<Vec3, columns + 1> trace{};
            for (int i = 0; i <= columns; ++i)
                trace[i] = projected(bandTracePoint(band, i, z));
            appendResponseTrace(scratch, [&](int i) { return trace[i]; }, columns + 1,
                                top || frame.bandDepthColours ? ink : muted, [](int) { return 1.0f; }, strokeRadius);

            const auto diamond = [&](float radius) -> std::array<Vec3, 4>
            {
                return {{centrePoint + Vec3{0, -radius, 0}, centrePoint + Vec3{radius, 0, 0},
                         centrePoint + Vec3{0, radius, 0}, centrePoint + Vec3{-radius, 0, 0}}};
            };
            const auto ring = [&](float outer, float inner, Vec3 colour)
            {
                const auto a = diamond(outer), b = diamond(inner);
                for (std::size_t i = 0; i < a.size(); ++i)
                {
                    const auto next = (i + 1) % a.size();
                    appendQuad(markerVertices, a[i], a[next], b[next], b[i], colour);
                }
            };
            constexpr float rim = .076f * markerPointsPerUnit;
            constexpr float fill = .048f * markerPointsPerUnit;
            constexpr float core = .023f * markerPointsPerUnit;
            if (selected)
            {
                ring(selectedMarkerRadius, rim, bg);
                ring(rim, fill, { 1.0f, 1.0f, 1.0f });
            }
            else
                ring(markerRadius, fill, bg);
            ring(fill, core, ink);
            const auto centre = diamond(core);
            appendQuad(markerVertices, centre[0], centre[1], centre[2], centre[3], muted);
        }
        const auto toClip = [&](auto& vertices) {
            for (auto& vertex : vertices)
            {
                vertex.point.x = 2.0f * vertex.point.x / projection.size.x - 1.0f;
                vertex.point.y = 1.0f - 2.0f * vertex.point.y / projection.size.y;
            }
        };
        toClip(scratch);
        toClip(markerVertices);
        outlines.upload(scratch);
        markers.upload(markerVertices);

    }


    void buildRelief()
    {
        reliefOrder.resize(frame.bands->size());
        for (std::size_t i = 0; i < reliefOrder.size(); ++i)
            reliefOrder[i] = i;
        const auto depthZ = [this](std::size_t i) { return worldZ(frame.depths[i]); };
        std::sort(reliefOrder.begin(), reliefOrder.end(), [&](std::size_t a, std::size_t b)
        {
            return depthZ(a) == depthZ(b) ? a < b : depthZ(a) > depthZ(b);
        });
        // A surface has only one height at a shared depth. Keep the first slot there;
        // all coincident bands still retain their own outlines.
        reliefOrder.erase(std::unique(reliefOrder.begin(), reliefOrder.end(), [&](std::size_t a, std::size_t b)
        {
            return depthZ(a) == depthZ(b);
        }), reliefOrder.end());

        scratch.clear();
        if (reliefOrder.empty())
        {
            relief.upload(scratch);
            return;
        }

        constexpr float falloffRate = 0.80f;
        constexpr float shoulderDepth = 0.12f / falloffRate * (2.0f * halfDepth);
        const auto frontZ = depthZ(reliefOrder.front()), backZ = depthZ(reliefOrder.back());
        const auto frontTipZ = std::min(halfDepth, frontZ + shoulderDepth);
        const auto backTipZ = std::max(-halfDepth, backZ - shoulderDepth);
        const auto& bands = *frame.bands;
        const auto* frontBand = &bands[reliefOrder.front()];
        const auto* backBand = &bands[reliefOrder.back()];
        const auto bandY = [](const Band* band, float sample)
        {
            return band != nullptr ? bandHeightAt(*band, sample) : 0.0f;
        };

        reliefSamples.clear();
        for (int i = 0; i < columns; ++i)
            reliefSamples.push_back(static_cast<float>(i));
        // Split where the bounding curves cross so triangles stay inside their local envelope.
        const auto addCrossings = [&](const Band* front, const Band* back)
        {
            auto previous = bandY(front, 0.0f) - bandY(back, 0.0f);
            for (int i = 1; i < columns; ++i)
            {
                const auto sample = static_cast<float>(i);
                const auto current = bandY(front, sample) - bandY(back, sample);
                if ((previous < 0.0f && current > 0.0f) || (previous > 0.0f && current < 0.0f))
                    reliefSamples.push_back(static_cast<float>(i - 1) + previous / (previous - current));
                previous = current;
            }
        };
        for (const auto band : reliefOrder)
            addCrossings(&bands[band], nullptr);
        for (std::size_t span = 1; span < reliefOrder.size(); ++span)
            addCrossings(&bands[reliefOrder[span - 1]], &bands[reliefOrder[span]]);
        std::sort(reliefSamples.begin(), reliefSamples.end());
        reliefSamples.erase(std::unique(reliefSamples.begin(), reliefSamples.end()), reliefSamples.end());

        const auto bg = rgb(frame.palette.background);
        const auto appendSpan = [&](const Band* front, const Band* back, float z0, float z1,
                                    Vec3 frontInk, Vec3 backInk, int steps)
        {
            const auto smooth = [](float t) { return t * t * (3.0f - 2.0f * t); };
            const auto slope = [](float t) { return 6.0f * t * (1.0f - t); };
            const auto gap = (z0 - z1) / (2.0f * halfDepth);
            // Nearby bands share a bridge; wide gaps get two local shoulders with a flat middle.
            const auto separate = front != nullptr && back != nullptr
                                ? smooth(std::clamp((gap - 0.12f) / 0.20f, 0.0f, 1.0f)) : 0.0f;
            const auto reach = std::min(0.5f, 0.14f / (falloffRate * gap));
            for (int row = scratch.empty() ? 0 : 1; row <= steps; ++row)
            {
                const auto t = static_cast<float>(row) / steps;
                const auto blend = smooth(t);
                const auto nearFront = std::min(t / reach, 1.0f);
                const auto nearBack = std::min((1.0f - t) / reach, 1.0f);
                const auto frontWeight = std::lerp(1.0f - blend, 1.0f - smooth(nearFront), separate);
                const auto backWeight = std::lerp(blend, 1.0f - smooth(nearBack), separate);
                const auto frontSlope = -std::lerp(slope(t), slope(nearFront) / reach, separate);
                const auto backSlope = std::lerp(slope(t), slope(nearBack) / reach, separate);
                const auto z = std::lerp(z0, z1, t);
                const auto ink = mix(frontInk, backInk, blend);
                const auto fade = front == nullptr ? backWeight : (back == nullptr ? frontWeight : 1.0f);
                const auto y = [&](float sample)
                {
                    return bandY(front, sample) * frontWeight + bandY(back, sample) * backWeight;
                };
                for (const auto sample : reliefSamples)
                {
                    const auto left = std::max(0.0f, sample - 1.0f);
                    const auto right = std::min(static_cast<float>(columns - 1), sample + 1.0f);
                    const auto height = y(sample);
                    const auto dx = (y(right) - y(left)) * (columns - 1) / (2.0f * halfWidth * (right - left));
                    const auto dz = (bandY(front, sample) * frontSlope + bandY(back, sample) * backSlope) / (z1 - z0);
                    const auto light = std::clamp((0.32f * dx + 0.84f - 0.44f * dz)
                                                 / std::sqrt(1.0f + dx * dx + dz * dz), 0.0f, 1.0f);
                    const auto opacity = 0.50f * fade * std::clamp((std::abs(height) / dbScale - 0.10f) / 12.0f, 0.0f, 1.0f);
                    scratch.push_back({ { worldX(sample / (columns - 1)), height, z },
                                        mix(bg, ink, mix(0.43f, 0.86f, light)), opacity });
                }
            }
        };
        if (frontTipZ > frontZ)
        {
            const auto ink = rgb(frame.bandColour(reliefOrder.front()));
            appendSpan(nullptr, frontBand, frontTipZ, frontZ, ink, ink, 6);
        }
        for (std::size_t span = 1; span < reliefOrder.size(); ++span)
        {
            const auto front = reliefOrder[span - 1], back = reliefOrder[span];
            const auto depth = frame.depths[back] - frame.depths[front];
            const auto steps = std::max(4, static_cast<int>(std::ceil(reliefSteps * depth)));
            appendSpan(&bands[front], &bands[back], depthZ(front), depthZ(back),
                       rgb(frame.bandColour(front)), rgb(frame.bandColour(back)), steps);
        }
        if (backZ > backTipZ)
        {
            const auto ink = rgb(frame.bandColour(reliefOrder.back()));
            appendSpan(backBand, nullptr, backZ, backTipZ, ink, ink, 6);
        }

        relief.indexGrid(static_cast<int>(scratch.size() / reliefSamples.size()),
                         static_cast<int>(reliefSamples.size()));
        relief.upload(scratch);
    }


    static float spectrumY(float level) { return floorY + 0.012f + 1.23f * level; }

    void buildSpectrum()
    {
        scratch.clear();
        if (std::any_of(frame.spectrum.begin(), frame.spectrum.end(), [](float level) { return level > 0.0f; }))
        {
            scratch.resize(2 * columns);
            const auto ink = rgb(frame.palette.spectrum);
            for (int i = 0; i < columns; ++i)
            {
                const auto level = frame.spectrum[i];
                const auto x = worldX(sampleX(i));
                const auto y = spectrumY(level);
                const auto opacity = 0.42f * level;
                scratch[i] = { { x, y, halfDepth }, ink, opacity };
                scratch[columns + i] = { { x, y, -halfDepth }, ink, opacity };
            }
        }
        spectrum.upload(scratch);

        if (!scratch.empty())
        {
            const auto traceInk = mix(rgb(frame.palette.spectrum), { 1.0f, 1.0f, 1.0f }, 0.30f);
            scratch.resize(columns);
            for (auto& vertex : scratch)
            {
                vertex.colour = traceInk;
                vertex.opacity = 1.0f;
            }
        }
        spectrumFront.upload(scratch);
    }

    // Match the input's -96..0 dBFS mapping: keep boost headroom and floor cuts at zero.
    static constexpr float spectrumDbRange = 96.0f;

    static float deltaOpacity(float level, float adjusted)
    {
        return 0.5824f * std::min(1.0f, 8.0f * level)
                       * std::min(1.0f, 8.0f * std::abs(adjusted - level));
    }

    void buildFrontSpectrumDelta()
    {
        scratch.clear();
        if (!frame.bands->empty() && spectrum.count != 0)
        {
            std::array<double, columns> sumDb{};
            for (const auto& band : *frame.bands)
                for (int i = 0; i < columns; ++i)
                    sumDb[i] += responseDbAt(band, float(i));

            const auto boostInk = rgb(frame.deltaColours ? (*frame.deltaColours)[0] : juce::Colour(0xff63dfff));
            const auto cutInk = rgb(frame.deltaColours ? (*frame.deltaColours)[1] : juce::Colour(0xffff9a77));
            struct Section
            {
                float x, level, adjusted;
            };
            const auto section = [&](int i) -> Section
            {
                const auto level = frame.spectrum[i];
                return { worldX(sampleX(i)), level,
                         std::max(0.0f, level + static_cast<float>(sumDb[i] / spectrumDbRange)) };
            };
            const auto appendSpan = [&](const Section& left, const Section& right, Vec3 ink)
            {
                const auto alphaLeft = deltaOpacity(left.level, left.adjusted);
                const auto alphaRight = deltaOpacity(right.level, right.adjusted);
                if (alphaLeft == 0.0f && alphaRight == 0.0f)
                    return;

                const Vertex a { { left.x, spectrumY(left.level), halfDepth }, ink, alphaLeft };
                const Vertex b { { left.x, spectrumY(left.adjusted), halfDepth }, ink, alphaLeft };
                const Vertex c { { right.x, spectrumY(right.adjusted), halfDepth }, ink, alphaRight };
                const Vertex d { { right.x, spectrumY(right.level), halfDepth }, ink, alphaRight };
                scratch.insert(scratch.end(), { a, b, c, a, c, d });
            };

            auto left = section(0);
            for (int i = 1; i < columns; ++i)
            {
                const auto right = section(i);
                const auto a = sumDb[i - 1], b = sumDb[i];
                if ((a < 0.0 && b > 0.0) || (a > 0.0 && b < 0.0))
                {
                    // Split at the net response's zero, before the cut floor can shift the crossing.
                    const auto t = static_cast<float>(a / (a - b));
                    const auto level = std::lerp(left.level, right.level, t);
                    const Section crossing { std::lerp(left.x, right.x, t), level, level };
                    appendSpan(left, crossing, a < 0.0 ? cutInk : boostInk);
                    appendSpan(crossing, right, b < 0.0 ? cutInk : boostInk);
                }
                else
                {
                    appendSpan(left, right, a < 0.0 || b < 0.0 ? cutInk : boostInk);
                }
                left = right;
            }
        }
        frontSpectrumDelta.upload(scratch);
    }

    void buildSpectrumDeltas()
    {
        scratch.clear();
        deltaIndices.clear();
        deltaCrestVertices.clear();
        if (std::any_of(frame.spectrum.begin(), frame.spectrum.end(), [](float level) { return level > 0.0f; }))
        {

            constexpr float maxReach = 0.24f * (2.0f * halfDepth);
            constexpr int stepsPerSide = 6;
            // Don't turn effectively invisible delta tails into an opaque baseline trace.
            constexpr float minCrestAlpha = 0.035f;
            constexpr float solidCrestAlpha = 0.32f;
            const bool top = frame.camera.view == CameraView::top;
            struct Section
            {
                float x, level, adjusted, alpha, reach;
                float delta() const { return adjusted - level; }
            };
            scratch.reserve(frame.bands->size() * columns * (2 * stepsPerSide + 1));
            deltaIndices.reserve(frame.bands->size() * (columns - 1) * 2 * stepsPerSide * 6);
            for (std::size_t b = 0; b < frame.bands->size(); ++b)
            {
                const auto& band = (*frame.bands)[b];
                const auto z = worldZ(frame.depths[b]);
                const auto bandInk = rgb(frame.bandColour(b));
                const auto cutInk = frame.bandDepthColours
                                  ? mix(bandInk, rgb(frame.deltaColours ? (*frame.deltaColours)[1] : juce::Colour(0xffe6ebff)), 0.62f) : bandInk;
                const auto section = [&](int i) -> Section
                {
                    const auto level = frame.spectrum[i];
                    const auto response = responseDbAt(band, float(i)) / spectrumDbRange;
                    const auto adjusted = std::max(0.0f, level + response);
                    const auto alpha = deltaOpacity(level, adjusted);
                    const auto reach = maxReach * std::min(1.0f, 4.0f * std::abs(response));
                    return { worldX(sampleX(i)), level, adjusted, alpha, reach };
                };
                const auto appendColumn = [&](const Section& s, Vec3 ink)
                {
                    const auto first = static_cast<GLuint>(scratch.size());
                    if (s.delta() == 0.0f)
                    {
                        scratch.push_back({ { s.x, spectrumY(s.level), z }, ink, 0.0f });
                        return first;
                    }

                    // Crop each shoulder at the plot edge without moving the peak or rescaling the falloff.
                    const auto backReach = std::min(s.reach, z + halfDepth);
                    const auto frontReach = std::min(s.reach, halfDepth - z);
                    for (int row = -stepsPerSide; row <= stepsPerSide; ++row)
                    {
                        const auto extent = row < 0 ? backReach : frontReach;
                        const auto distance = extent * (static_cast<float>(std::abs(row)) / stepsPerSide);
                        const auto sampleZ = std::clamp(z + (row < 0 ? -distance : distance), -halfDepth, halfDepth);
                        const auto t = 1.0f - distance / s.reach;
                        // A nonzero slope at the crest keeps the profile pointed instead of domed.
                        const auto weight = t * (0.35f + 0.65f * t);
                        scratch.push_back({ { s.x, spectrumY(std::lerp(s.level, s.adjusted, weight)), sampleZ },
                                            ink, s.alpha * weight });
                    }
                    return first;
                };

                const auto flushCrest = [&]
                {
                    if (top)
                    {
                        for (std::size_t i = 1; i < deltaCrestRun.size(); ++i)
                        {
                            deltaCrestVertices.push_back(deltaCrestRun[i - 1]);
                            deltaCrestVertices.push_back(deltaCrestRun[i]);
                        }
                    }
                    else
                    {
                        appendResponseTrace(deltaCrestVertices, [&](int i) { return deltaCrestRun[i].point; },
                                            static_cast<int>(deltaCrestRun.size()), bandInk,
                                            [&](int i) { return deltaCrestRun[i].opacity; });
                    }
                    deltaCrestRun.clear();
                };
                const auto appendCrestSpan = [&](const Section& left, const Section& right)
                {
                    const bool leftVisible = left.alpha > minCrestAlpha;
                    const bool rightVisible = right.alpha > minCrestAlpha;
                    if (!leftVisible && !rightVisible)
                        return;

                    const auto crossing = leftVisible == rightVisible ? 0.0f
                        : (minCrestAlpha - left.alpha) / (right.alpha - left.alpha);
                    const auto point = [&](float t) -> Vertex
                    {
                        const auto strength = std::lerp(left.alpha, right.alpha, t);
                        const auto fade = std::clamp((strength - minCrestAlpha) / (solidCrestAlpha - minCrestAlpha),
                                                     0.0f, 1.0f);
                        return { { std::lerp(left.x, right.x, t),
                                   std::lerp(spectrumY(left.adjusted), spectrumY(right.adjusted), t), z },
                                 bandInk, fade * fade * (3.0f - 2.0f * fade) };
                    };
                    const auto a = point(leftVisible ? 0.0f : crossing);
                    const auto b = point(rightVisible ? 1.0f : crossing);
                    if (a.point.x < b.point.x)
                    {
                        if (deltaCrestRun.empty())
                            deltaCrestRun.push_back(a);
                        deltaCrestRun.push_back(b);
                    }
                    if (!rightVisible)
                        flushCrest();
                };

                std::optional<GLuint> previousColumn;
                const auto appendSpan = [&](const Section& left, const Section& right, Vec3 ink)
                {
                    appendCrestSpan(left, right);
                    if (left.alpha == 0.0f && right.alpha == 0.0f)
                    {
                        previousColumn.reset();
                        return;
                    }

                    const bool leftPole = left.delta() == 0.0f, rightPole = right.delta() == 0.0f;
                    auto a = previousColumn ? *previousColumn : appendColumn(left, ink);
                    auto c = appendColumn(right, ink);
                    if (rightPole)
                        previousColumn.reset();
                    else
                        previousColumn = c;
                    const GLuint leftStride = leftPole ? 0 : 1, rightStride = rightPole ? 0 : 1;
                    for (int row = 0; row < 2 * stepsPerSide; ++row)
                    {
                        if (leftStride != 0)
                            deltaIndices.insert(deltaIndices.end(), { a, a + 1, c });
                        if (rightStride != 0)
                            deltaIndices.insert(deltaIndices.end(), { c, a + leftStride, c + 1 });
                        a += leftStride;
                        c += rightStride;
                    }
                };

                auto a = section(0);
                for (int i = 1; i < columns; ++i)
                {
                    const auto next = section(i);
                    const auto left = a.delta(), right = next.delta();
                    if ((left < 0.0f && right > 0.0f) || (left > 0.0f && right < 0.0f))
                    {
                        // Duplicate the transparent crossing so neither side interpolates the other's hue.
                        const auto t = left / (left - right);
                        const auto level = std::lerp(a.level, next.level, t);
                        const Section crossing { std::lerp(a.x, next.x, t), level, level, 0.0f, 0.0f };
                        appendSpan(a, crossing, left < 0.0f ? cutInk : bandInk);
                        appendSpan(crossing, next, right < 0.0f ? cutInk : bandInk);
                    }
                    else
                    {
                        appendSpan(a, next, left < 0.0f || right < 0.0f ? cutInk : bandInk);
                    }
                    a = next;
                }
                flushCrest();
            }
        }
        spectrumDeltaCrests.upload(deltaCrestVertices);
        spectrumDeltas.upload(scratch);
        if (!deltaIndices.empty())
            spectrumDeltas.uploadIndices(deltaIndices, GL_DYNAMIC_DRAW);
    }

    SpatialEqView& owner;
   #if JUCE_WINDOWS
    std::optional<juce::Component> nativeSurface;
    bool routingResumePending = false; // Message thread only.
    std::atomic<HWND> renderedSurface { nullptr };
   #endif
    juce::OpenGLContext context;
    Frame ui;
    juce::CriticalSection frameLock;
    Frame pending = ui;

    // Scheduling and input state are confined to the message thread.
    std::optional<juce::VBlankAttachment> vblank;
    std::optional<double> lastDisplayTimestamp, nextDisplayDeadline;
    Clock::time_point lastVBlankArrival, lastDepthTick;
    bool dirty = false, depthMoving = false, usingFallback = false, allowHighRefreshRate = false;

    // The context thread owns meshes, staging memory and the rendered snapshot.
    Frame frame;
    std::uint64_t seenBand = 0, seenSpectrum = 0, seenPalette = 0;
    std::unique_ptr<juce::OpenGLShaderProgram> program;
    GLint cameraUniform = -1, spectrumSlicesUniform = -1;
    bool seenReferenceStyle = false;
    CameraView seenView = CameraView::threeD;
    int seenSelectedBand = -1;
    std::array<float, 16> seenOutlineMatrix{};
    juce::Point<float> seenOutlineSize;
    std::vector<GLuint> deltaIndices;
    Mesh grid, outlines, spectrum, spectrumFront, spectrumDeltas, spectrumDeltaCrests, relief, markers;
    Mesh frontSpectrumDelta, motionOutlines;
    std::uint64_t seenMotion = 0;
    std::vector<Vertex> markerVertices, deltaCrestVertices, deltaCrestRun;
    std::vector<std::size_t> reliefOrder;
    std::vector<float> reliefSamples;
    std::vector<Vertex> scratch;
};

SpatialEqView::SpatialEqView() : renderer(std::make_unique<Renderer>(*this))
{
    setOpaque(true);
    setWantsKeyboardFocus(false);
    setMouseClickGrabsKeyboardFocus(false);
    renderer->attach();
}

SpatialEqView::~SpatialEqView() = default;

void SpatialEqView::setBands(const std::vector<Band>& bands)
{
    JUCE_ASSERT_MESSAGE_THREAD
    if (!renderer->sameBandOrder(bands))
        cancelBandEdit();
    renderer->setBands(bands);
}

void SpatialEqView::setBandEditCallbacks(BandEditCallbacks callbacks)
{
    JUCE_ASSERT_MESSAGE_THREAD
    cancelBandEdit();
    bandEdits = std::move(callbacks);
}

void SpatialEqView::setSelectedBand(int index)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setSelectedBand(index);
}

void SpatialEqView::setSpectrum(const Samples& level, const Samples& /* spread */)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setSpectrum(level);
}

void SpatialEqView::setSpectrumSliceSpacing(float spacing)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setSpectrumSliceSpacing(spacing);
}


void SpatialEqView::setReferenceStyle(bool enabled)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setReferenceStyle(enabled);
}

void SpatialEqView::setPalette(juce::Colour background, juce::Colour grid, juce::Colour spectrum)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setPalette({ background.withAlpha(1.0f), grid.withAlpha(1.0f), spectrum.withAlpha(1.0f) });
}

void SpatialEqView::setBandDepthColours(juce::Colour front, juce::Colour back)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setBandDepthColours(front, back);
}

void SpatialEqView::setDeltaColours(juce::Colour boost, juce::Colour cut)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setDeltaColours(boost, cut);
}

void SpatialEqView::cancelBandEdit()
{
    const bool moving = edit.dragging;
    edit = {};
    if (moving && bandEdits.endMove)
        bandEdits.endMove();
}

void SpatialEqView::visibilityChanged()
{
    if (!isShowing()) cancelBandEdit();
}

void SpatialEqView::parentHierarchyChanged()
{
    if (!isShowing()) cancelBandEdit();
}

void SpatialEqView::setAllowHighRefreshRate(bool allow)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setAllowHighRefreshRate(allow);
}

void SpatialEqView::setCameraView(CameraView view)
{
    JUCE_ASSERT_MESSAGE_THREAD
    if (!renderer->setCameraView(view))
        return;
    renderer->orbiting = false;
    cancelBandEdit();
    notifyCameraViewChanged();
}

void SpatialEqView::notifyCameraViewChanged()
{
    if (auto changed = onCameraViewChanged)
        changed(renderer->cameraView());
}

#if JUCE_WINDOWS
void SpatialEqView::setRoutingDragPreview(bool enabled)
{
    JUCE_ASSERT_MESSAGE_THREAD
    if (routingDragActive == enabled)
        return;

    routingDragActive = enabled;
    if (enabled)
    {
        if (auto snapshot = renderer->suspendForRoutingDrag(); snapshot.isValid())
            routingDragPreview = std::move(snapshot);
    }
    else
        renderer->resumeAfterRoutingDrag();
    repaint();
}

void SpatialEqView::resized() { renderer->resizeNativeSurface(); }
#endif

void SpatialEqView::paint(juce::Graphics& g)
{
    g.fillAll(renderer->background());
   #if JUCE_WINDOWS
    renderer->prepareRoutingPreviewPaint();
    if (routingDragPreview.isValid())
        g.drawImage(routingDragPreview, getLocalBounds().toFloat());
   #endif
}

void SpatialEqView::mouseDown(const juce::MouseEvent& event)
{
    const auto firstClickBand = edit.firstClickBand;
    cancelBandEdit();
    renderer->orbiting = event.mods.isMiddleButtonDown()
                         && !event.mods.isLeftButtonDown() && !event.mods.isRightButtonDown();
    if (renderer->orbiting)
    {
        renderer->beginOrbit();
        return;
    }
    if (!event.mods.isLeftButtonDown() || event.mods.isMiddleButtonDown() || event.mods.isRightButtonDown())
        return;
    const bool top = renderer->cameraView() == CameraView::top;
    const bool canMove = top ? static_cast<bool>(bandEdits.moveFrequency) : static_cast<bool>(bandEdits.move || bandEdits.moveByGainDelta);
    if (!bandEdits.add && !bandEdits.addAtDepth && !bandEdits.select && !bandEdits.remove && !canMove)
        return;

    const auto hit = renderer->hitMarker(event.position);
    if (event.getNumberOfClicks() != 1)
    {
        // A click that created a band cannot be the first click of a removal.
        if (event.getNumberOfClicks() == 2 && hit && hit->index == firstClickBand)
            edit.doubleClickBand = hit->index;
        return;
    }
    if (!hit)
    {
        if (bandEdits.addAtDepth)
            edit.traceAdd = renderer->hitResponseTrace(event.position);
        edit.pendingAdd = edit.traceAdd.has_value()
                       || (bandEdits.add && renderer->pointInPlot(event.position).has_value());
        return;
    }

    edit.firstClickBand = hit->index;
    if (canMove)
    {
        edit.dragBand = hit->index;
        edit.planeZ = hit->z;
        edit.grabOffset = event.position - hit->centre;
        edit.gainStart = hit->centre;
    }
    if (bandEdits.select || canMove || bandEdits.remove)
    {
        setSelectedBand(hit->index);
        if (auto select = bandEdits.select)
            select(static_cast<std::size_t>(hit->index));
    }
}

void SpatialEqView::mouseDrag(const juce::MouseEvent& event)
{
    if (renderer->orbiting)
    {
        if (event.mods.isMiddleButtonDown() && !event.mods.isLeftButtonDown() && !event.mods.isRightButtonDown()
            && renderer->orbit(event.getOffsetFromDragStart()))
            notifyCameraViewChanged();
        return;
    }
    if (!event.mods.isLeftButtonDown() || event.mods.isMiddleButtonDown() || event.mods.isRightButtonDown())
    {
        cancelBandEdit();
        return;
    }
    if (!edit.dragging && event.getDistanceFromDragStart() < dragThreshold)
        return;

    edit.pendingAdd = false;
    edit.firstClickBand = edit.doubleClickBand = -1;
    if (edit.dragBand < 0)
        return;

    edit.dragging = true;
    const auto pixel = event.position - edit.grabOffset;
    if (renderer->cameraView() == CameraView::top)
    {
        if (const auto point = renderer->pointInTopPlane(pixel))
            if (auto move = bandEdits.moveFrequency)
                move(static_cast<std::size_t>(edit.dragBand), positionAt(point->x));
        return;
    }
    if (const auto point = renderer->pointOnPlane(pixel, edit.planeZ)) {
        const auto band = static_cast<std::size_t>(edit.dragBand);
        if (auto move = bandEdits.moveByGainDelta) {
            // Horizontal screen motion must not write Gain, even in perspective.
            const auto origin = renderer->pointOnPlane(edit.gainStart, edit.planeZ);
            const auto vertical = renderer->pointOnPlane({edit.gainStart.x, pixel.y}, edit.planeZ);
            if (origin && vertical)
                move(band, positionAt(point->x), (vertical->y - origin->y) / dbScale);
        } else if (auto move = bandEdits.move)
            move(band, positionAt(point->x), gainAt(point->y));
    }
}

void SpatialEqView::mouseUp(const juce::MouseEvent& event)
{
    renderer->orbiting = false;
    const bool moving = std::exchange(edit.dragging, false);
    edit.dragBand = -1;
    if (moving && bandEdits.endMove) bandEdits.endMove();
    const bool dragged = event.getDistanceFromDragStart() >= dragThreshold;
    if (dragged)
        edit.firstClickBand = edit.doubleClickBand = -1;
    auto trace = std::exchange(edit.traceAdd, std::nullopt);
    if (!std::exchange(edit.pendingAdd, false) || dragged || event.getNumberOfClicks() != 1
        || renderer->hitMarker(event.position))
        return;

    if (auto addAtDepth = bandEdits.addAtDepth)
    {
        if (!trace)
            trace = renderer->hitResponseTrace(event.position);
        if (trace)
        {
            addAtDepth(trace->position, trace->gainDb, trace->depth);
            return;
        }
    }

    if (const auto point = renderer->pointInPlot(event.position))
        if (auto add = bandEdits.add)
            add(positionAt(point->x), gainAt(point->y));
}

void SpatialEqView::mouseDoubleClick(const juce::MouseEvent& event)
{
    const auto band = std::exchange(edit.doubleClickBand, -1);
    if (band < 0 || event.getDistanceFromDragStart() >= dragThreshold)
        return;
    if (const auto hit = renderer->hitMarker(event.position); hit && hit->index == band)
        if (auto remove = bandEdits.remove)
        {
            setSelectedBand(-1);
            remove(static_cast<std::size_t>(band));
        }
}

void SpatialEqView::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (event.mods.isAltDown() && std::isfinite(wheel.deltaY) && wheel.deltaY != 0.0f
        && !renderer->orbiting && edit.dragBand < 0 && !edit.pendingAdd)
    {
        if (auto adjustQ = bandEdits.adjustQ)
            if (const auto hit = renderer->hitMarker(event.position))
            {
                adjustQ(static_cast<std::size_t>(hit->index), wheel.deltaY);
                return;
            }
    }
    if (!event.mods.isAltDown() && std::isfinite(wheel.deltaY) && wheel.deltaY != 0.0f
        && !renderer->orbiting && edit.dragBand < 0 && !edit.pendingAdd)
    {
        renderer->zoom(wheel.deltaY);
        return;
    }
    juce::Component::mouseWheelMove(event, wheel);
}
