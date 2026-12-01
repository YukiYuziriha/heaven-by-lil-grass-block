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
constexpr float markerRadius = 0.063f, selectedMarkerRadius = 0.090f;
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

float proximity(float distance, float radius)
{
    const auto t = std::max(0.0f, 1.0f - std::abs(distance) / radius);
    return t * t * (3.0f - 2.0f * t);
}

struct Vec3
{
    float x, y, z;

    Vec3 operator+(Vec3 b) const { return { x + b.x, y + b.y, z + b.z }; }
    Vec3 operator*(float s) const { return { x * s, y * s, z * s }; }
    float dot(Vec3 b) const { return x * b.x + y * b.y + z * b.z; }
};

Vec3 bandPoint(const Band& band, int i, float z)
{
    return { worldX(sampleX(i)), responseY(band.responseDb[i]), z };
}

float bandHeightAt(const Band& band, float sample)
{
    const auto i = std::min(static_cast<int>(sample), columns - 2);
    return std::lerp(responseY(band.responseDb[i]), responseY(band.responseDb[i + 1]), sample - i);
}

Vec3 markerPoint(const Band& band, float depth)
{
    return { worldX(band.position), bandHeightAt(band, band.position * (columns - 1)), worldZ(depth) };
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

template <typename PointAt>
void appendResponseTrace(std::vector<Vertex>& vertices, const PointAt& point, float halfThickness, Vec3 ink)
{
    const auto offset = [&](int i) -> Vec3
    {
        const auto a = point(std::max(i - 1, 0)), b = point(std::min(i + 1, columns - 1));
        const auto dx = b.x - a.x, dy = b.y - a.y;
        const auto scale = halfThickness / std::sqrt(dx * dx + dy * dy);
        return { -dy * scale, dx * scale, 0.0f };
    };
    auto a = point(0), n = offset(0);
    for (int i = 1; i < columns; ++i)
    {
        const auto b = point(i), m = offset(i);
        appendQuad(vertices, a + n, a + n * -1.0f, b + m * -1.0f, b + m, ink);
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
        indexCount = static_cast<GLsizei>(indices.size());
        if (ebo == 0)
            glGenBuffers(1, &ebo);
        glBindVertexArray(vao);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(GLuint)),
                     indices.data(), GL_STATIC_DRAW);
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

struct Camera
{
    float yaw = 0.23f;
    float pitch = 0.49f;
    float zoom = 1.5f;

    std::array<float, 16> matrix(float aspect) const
    {
        constexpr float distance = 8.7f, nearPlane = 0.5f, farPlane = 24.0f;
        constexpr Vec3 pivot { 0.0f, -0.22f, 0.0f };
        const auto cy = std::cos(yaw), sy = std::sin(yaw);
        const auto cp = std::cos(pitch), sp = std::sin(pitch);
        const Vec3 right { cy, 0.0f, -sy }, up { -sy * sp, cp, -cy * sp }, back { sy * cp, sp, cy * cp };
        const auto eye = pivot + back * distance;
        const float py = zoom * distance / std::max(2.28f, 3.24f / aspect), px = py / aspect;
        constexpr float dz = -(farPlane + nearPlane) / (farPlane - nearPlane);
        constexpr float dw = -2.0f * farPlane * nearPlane / (farPlane - nearPlane);
        return { px * right.x, py * up.x, dz * back.x, -back.x,
                 px * right.y, py * up.y, dz * back.y, -back.y,
                 px * right.z, py * up.z, dz * back.z, -back.z,
                 -px * right.dot(eye), -py * up.dot(eye), dw - dz * back.dot(eye), back.dot(eye) };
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
    uniform vec3 uSpectrumSlices; // front Z, slice spacing (zero for other meshes), reference fade flag
    out vec4 fragColour;

    void main()
    {
        fragColour = vColour;
        // Shade the profiles on the fill itself so they cannot fight it for depth.
        if (uSpectrumSlices.y > 0.0)
        {
            float fromFront = uSpectrumSlices.x - vWorldZ;
            float slice = fromFront / uSpectrumSlices.y;
            float footprint = max(fwidth(slice), 0.0001);
            float baseAlpha = vColour.a;
            if (uSpectrumSlices.z > 0.0)
            {
                float depth = fromFront / (2.0 * uSpectrumSlices.x);
                baseAlpha *= 1.0 - smoothstep(0.34, 1.0, depth);
                fragColour.a = baseAlpha;
            }
            float nearest = floor(slice + 0.5);
            if (nearest >= 1.0 && nearest * uSpectrumSlices.y < 2.0 * uSpectrumSlices.x - 0.0001)
            {
                float coverage = 1.0 - smoothstep(0.0, footprint, abs(slice - nearest));
                coverage *= 1.0 - smoothstep(0.30, 0.60, footprint);
                float lineAlpha = min(0.18, 0.48 * vColour.a) * coverage;
                float fillAlpha = baseAlpha * (1.0 - lineAlpha);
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
        stopScheduling();
        context.detach();
        context.setRenderer(nullptr);
    }

    void attach() { context.attachTo(owner); }
    juce::Colour background() const { return ui.palette.background; }

    void setBands(const std::vector<Band>& bands)
    {
        const auto& old = *ui.bands;
        auto next = std::make_shared<std::vector<Band>>(bands);
        bool visualsChanged = next->size() != old.size();
        bool targetsChanged = visualsChanged;
        for (std::size_t i = 0; i < next->size(); ++i)
        {
            auto& band = (*next)[i];
            band.position = unit(band.position, 0.5f);
            band.depth = unit(band.depth);
            band.colour = band.colour.withAlpha(1.0f);
            for (auto& db : band.responseDb)
                db = finiteOr(db);

            if (i < old.size())
            {
                visualsChanged |= band.position != old[i].position || band.colour != old[i].colour
                                  || band.responseDb != old[i].responseDb;
                targetsChanged |= band.depth != old[i].depth;
            }
        }


        if (!visualsChanged && !targetsChanged)
            return;

        ui.depths.resize(next->size());
        for (auto i = old.size(); i < next->size(); ++i)
            ui.depths[i] = (*next)[i].depth;
        ui.bands = std::move(next);


        if (visualsChanged)
        {
            ++ui.bandVersion;
            requestFrame();
        }
        if (targetsChanged)
            updateDepthMotion();
    }

    void setSpectrum(const Samples& level, const Samples& spread)
    {
        Samples nextLevel{}, nextSpread{};
        for (int i = 0; i < columns; ++i)
        {
            nextLevel[i] = unit(level[i]);
            nextSpread[i] = unit(spread[i]);
        }
        const auto changed = ui.spectrum != nextLevel || (ui.referenceStyle && ui.spread != nextSpread);
        ui.spectrum = nextLevel;
        ui.spread = nextSpread;
        if (changed)
        {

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
            ++ui.spectrumVersion;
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

    void setAllowHighRefreshRate(bool allow)
    {
        if (allowHighRefreshRate != allow)
        {
            allowHighRefreshRate = allow;
            nextDisplayDeadline.reset();
        }
    }

    std::size_t bandCount() const { return ui.bands->size(); }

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
        float bestDistance = 0.0f, bestW = 0.0f;
        bool bestInside = false;
        for (std::size_t i = 0; i < bandCount(); ++i)
        {
            const auto index = static_cast<int>(i);
            const auto point = markerPoint((*ui.bands)[i], ui.depths[i]);
            const auto centre = projection->project(point);
            const auto offset = pixel - centre;
            const auto distance = offset.x * offset.x + offset.y * offset.y;
            const auto planePoint = projection->unproject(pixel, point.z);
            const auto radius = ui.selectedBand == index ? selectedMarkerRadius : markerRadius;
            const bool inside = planePoint && std::abs(planePoint->x - point.x)
                                             + std::abs(planePoint->y - point.y) <= radius;
            if (!inside && distance > 8.0f * 8.0f)
                continue;

            // Prefer a visible diamond to hit slop. Overlapping diamonds are depth-tested.
            const auto w = projection->clipW(inside ? *planePoint : point);
            if (hit && (bestInside != inside ? bestInside
                       : !inside && distance != bestDistance ? bestDistance < distance
                       : bestW < w))
                continue;

            hit = MarkerHit { index, centre, point.z };
            bestDistance = distance;
            bestW = w;
            bestInside = inside;
        }
        return hit;
    }

    std::optional<Vec3> pointOnPlane(juce::Point<float> pixel, float z) const
    {
        if (const auto projection = plotProjection())
            return projection->unproject(pixel, z);
        return {};
    }

    std::optional<Vec3> pointInPlot(juce::Point<float> pixel) const
    {
        if (!owner.getLocalBounds().toFloat().contains(pixel))
            return {};
        const auto point = pointOnPlane(pixel, worldZ(0.0f));
        if (point && std::abs(point->x) <= halfWidth && std::abs(point->y) <= responseY(dbLimit))
            return point;
        return {};
    }

    Camera camera() const { return ui.camera; }

    void orbit(Camera start, juce::Point<int> delta)
    {
        const auto yaw = std::clamp(start.yaw - 0.007f * static_cast<float>(delta.x), -0.95f, 0.95f);
        const auto pitch = std::clamp(start.pitch + 0.007f * static_cast<float>(delta.y), 0.12f, 1.10f);
        if (yaw != ui.camera.yaw || pitch != ui.camera.pitch)
        {
            ui.camera.yaw = yaw;
            ui.camera.pitch = pitch;
            requestFrame();
        }
    }

    void zoom(float delta)
    {
        const auto next = std::clamp(ui.camera.zoom + delta * 0.5f, 1.0f, 1.5f);
        if (next != ui.camera.zoom)
        {
            ui.camera.zoom = next;
            requestFrame();
        }
    }

    bool orbiting = false;
    Camera dragStart;

private:
    std::optional<PlotProjection> plotProjection() const
    {
        const auto size = owner.getLocalBounds().getBottomRight().toFloat();
        if (size.x <= 0.0f || size.y <= 0.0f)
            return {};
        return PlotProjection { size, ui.camera.matrix(size.x / size.y) };
    }

    struct Frame
    {
        std::shared_ptr<const std::vector<Band>> bands = std::make_shared<const std::vector<Band>>();
        std::vector<float> depths;
        Samples spectrum{}, spread{};
        Palette palette;
        Camera camera;
        int selectedBand = -1;
        float spectrumSliceSpacing = defaultSpectrumSliceSpacing;
        bool referenceStyle = false;
        std::uint64_t bandVersion = 1, spectrumVersion = 1, paletteVersion = 1;
    };

    static constexpr int watchdogMs = 50;
    static constexpr int fallbackMs = 17;
    static constexpr double cappedInterval = 1.0 / 100.0;

    bool hasWork() const { return dirty || depthMoving; }
    bool canSchedule() const { return owner.isShowing() && !owner.getLocalBounds().isEmpty(); }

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

    void componentMovedOrResized(bool, bool resized) override
    {
        if (resized)
            refreshScheduling();
    }
    void componentPeerChanged() override { refreshScheduling(); }
    void componentVisibilityChanged() override { refreshScheduling(); }
    using juce::ComponentMovementWatcher::componentMovedOrResized;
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

    void submitFrame(Clock::time_point now)
    {
        if (depthMoving)
            advanceDepth(now);
        if (!dirty)
            return;

        {
            const juce::ScopedLock lock(frameLock);
            pending = ui;
        }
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
        markers.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        relief.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        spectrum.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        spectrum.indexGrid(3);
        spectrumFront.create(static_cast<GLuint>(pos), static_cast<GLuint>(colour));
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        seenBand = seenSpectrum = seenPalette = 0;
        seenReferenceStyle = false;
    }

    void openGLContextClosing() override
    {
        grid.release();
        outlines.release();
        markers.release();
        spectrum.release();
        spectrumFront.release();
        relief.release();
        program.reset();
    }

    void renderOpenGL() override
    {
        {
            const juce::ScopedLock lock(frameLock);
            frame = pending;
        }
        GLint viewport[4]{};
        glGetIntegerv(GL_VIEWPORT, viewport);
        if (viewport[2] <= 0 || viewport[3] <= 0)
            return;

        const auto bg = rgb(frame.palette.background);
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        glClearColor(bg.x, bg.y, bg.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        if (program == nullptr)
            return;

        const bool paletteChanged = seenPalette != frame.paletteVersion;
        const bool bandsChanged = seenBand != frame.bandVersion;
        const bool referenceBandsChanged = frame.referenceStyle && (bandsChanged || !seenReferenceStyle);
        if (paletteChanged) buildGrid();
        if (bandsChanged || paletteChanged || seenSelectedBand != frame.selectedBand)
            buildOutlines();
        if (referenceBandsChanged)
            buildSpectrumPlacement();
        if (frame.referenceStyle && (referenceBandsChanged || paletteChanged))
            buildRelief();
        if (paletteChanged || referenceBandsChanged || seenSpectrum != frame.spectrumVersion)
            buildSpectrum();
        seenReferenceStyle = frame.referenceStyle;
        seenBand = frame.bandVersion;
        seenSelectedBand = frame.selectedBand;
        seenSpectrum = frame.spectrumVersion;
        seenPalette = frame.paletteVersion;

        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glLineWidth(1.0f);
        program->use();
        const auto matrix = frame.camera.matrix(static_cast<float>(viewport[2]) / static_cast<float>(viewport[3]));
        glUniformMatrix4fv(cameraUniform, 1, GL_FALSE, matrix.data());
        grid.draw(GL_LINES);
        outlines.draw(GL_TRIANGLES);

        // Bias the fills, not the outlines, at their shared edges.
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.0f, 1.0f);
        if (spectrum.count != 0)
        {
            glUniform3f(spectrumSlicesUniform, halfDepth, 2.0f * halfDepth * frame.spectrumSliceSpacing,
                        frame.referenceStyle ? 1.0f : 0.0f);
            drawTranslucentSurface(spectrum, GL_TRIANGLES);
            glUniform3f(spectrumSlicesUniform, 0.0f, 0.0f, 0.0f);
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
        spectrumFront.draw(GL_LINE_STRIP);

        // The EQ relief may tint the spectrum, but its transparent edges must not cut it out.
        if (frame.referenceStyle && relief.count != 0)
        {
            glEnable(GL_POLYGON_OFFSET_FILL);
            drawTranslucentSurface(relief, GL_TRIANGLES, GL_ONE);
            glDisable(GL_POLYGON_OFFSET_FILL);
        }
        // Markers are UI handles: ignore scene depth but preserve depth between handles.
        if (markers.count != 0)
        {
            glClear(GL_DEPTH_BUFFER_BIT);
            markers.draw(GL_TRIANGLES);
        }
        glDisable(GL_DEPTH_TEST);
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glUseProgram(0);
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

    void buildOutlines()
    {
        scratch.clear();
        markerVertices.clear();

        const auto bg = rgb(frame.palette.background);
        for (std::size_t bandIndex = 0; bandIndex < frame.bands->size(); ++bandIndex)
        {
            const auto& band = (*frame.bands)[bandIndex];
            const auto [x, y, z] = markerPoint(band, frame.depths[bandIndex]);
            const bool selected = frame.selectedBand == static_cast<int>(bandIndex);
            const auto ink = rgb(band.colour);
            const auto muted = mix(bg, ink, 0.58f);
            const auto point = [&band, z](int i) { return bandPoint(band, i, z); };
            appendQuad(scratch, { x - 0.004f, 0.0f, z }, { x + 0.004f, 0.0f, z },
                       { x + 0.004f, y, z }, { x - 0.004f, y, z }, mix(bg, ink, 0.40f));
            appendResponseTrace(scratch, point, 0.006f, muted);

            const auto diamond = [&](float radius) -> std::array<Vec3, 4>
            {
                return {{ { x, y + radius, z }, { x + radius, y, z },
                          { x, y - radius, z }, { x - radius, y, z } }};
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
            if (selected)
            {
                ring(selectedMarkerRadius, 0.076f, bg);
                ring(0.076f, 0.048f, { 1.0f, 1.0f, 1.0f });
            }
            else
                ring(markerRadius, 0.048f, bg);
            ring(0.048f, 0.023f, ink);
            const auto centre = diamond(0.023f);
            appendQuad(markerVertices, centre[0], centre[1], centre[2], centre[3], muted);
        }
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
        const auto appendSpan = [&](const Band* front, const Band* back, float z0, float z1, int steps)
        {
            const auto frontInk = rgb((front != nullptr ? front : back)->colour);
            const auto backInk = rgb((back != nullptr ? back : front)->colour);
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
            appendSpan(nullptr, frontBand, frontTipZ, frontZ, 6);
        for (std::size_t span = 1; span < reliefOrder.size(); ++span)
        {
            const auto front = reliefOrder[span - 1], back = reliefOrder[span];
            const auto depth = frame.depths[back] - frame.depths[front];
            const auto steps = std::max(4, static_cast<int>(std::ceil(reliefSteps * depth)));
            appendSpan(&bands[front], &bands[back], depthZ(front), depthZ(back), steps);
        }
        if (backZ > backTipZ)
            appendSpan(backBand, nullptr, backZ, backTipZ, 6);

        relief.indexGrid(static_cast<int>(scratch.size() / reliefSamples.size()),
                         static_cast<int>(reliefSamples.size()));
        relief.upload(scratch);
    }

    void buildSpectrumPlacement()
    {
        for (int i = 0; i < columns; ++i)
        {
            // Pull reach toward nearby bands without assigning any bin to a single band.
            float weightSum = 0.30f, depthSum = 0.30f * 0.25f;
            for (std::size_t b = 0; b < frame.bands->size(); ++b)
            {
                const auto& band = (*frame.bands)[b];
                const auto local = proximity(sampleX(i) - band.position, 0.22f);
                const auto response = std::min(1.0f, std::abs(band.responseDb[i]) / 12.0f);
                const auto weight = std::max(local, response);
                weightSum += weight;
                depthSum += weight * frame.depths[b];
            }
            spectrumPlacement[i] = depthSum / weightSum;
        }
    }

    void buildSpectrum()
    {
        scratch.clear();
        if (std::any_of(frame.spectrum.begin(), frame.spectrum.end(), [](float level) { return level > 0.0f; }))
        {
            scratch.resize(3 * columns);
            const auto ink = rgb(frame.palette.spectrum);
            for (int i = 0; i < columns; ++i)
            {
                const auto level = frame.spectrum[i];
                const auto x = worldX(sampleX(i));
                const auto y = floorY + 0.012f + 1.23f * level;
                const auto opacity = 0.58f * level;
                scratch[i] = { { x, y, halfDepth }, ink, opacity };
                if (frame.referenceStyle)
                {
                    // Spread and band placement shift the opacity knee, not the spectrum height.
                    const auto reach = 0.10f + 0.60f * frame.spread[i] + 0.30f * spectrumPlacement[i];
                    scratch[columns + i] = { { x, y, worldZ(reach) }, ink, opacity * 0.22f };
                    scratch[2 * columns + i] = { { x, y, -halfDepth }, ink, 0.0f };
                }
                else
                {
                    scratch[columns + i] = { { x, y, 0.0f }, ink, opacity * 0.88f };
                    scratch[2 * columns + i] = { { x, y, -halfDepth }, ink, opacity * 0.76f };
                }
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

    SpatialEqView& owner;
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
    int seenSelectedBand = -1;
    Samples spectrumPlacement{};
    Mesh grid, outlines, spectrum, spectrumFront, relief, markers;
    std::vector<Vertex> markerVertices;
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
    if (bands.size() != renderer->bandCount())
        edit = {};
    renderer->setBands(bands);
}

void SpatialEqView::setBandEditCallbacks(BandEditCallbacks callbacks)
{
    JUCE_ASSERT_MESSAGE_THREAD
    edit = {};
    bandEdits = std::move(callbacks);
}

void SpatialEqView::setSelectedBand(int index)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setSelectedBand(index);
}

void SpatialEqView::setSpectrum(const Samples& level, const Samples& spread)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setSpectrum(level, spread);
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

void SpatialEqView::setAllowHighRefreshRate(bool allow)
{
    JUCE_ASSERT_MESSAGE_THREAD
    renderer->setAllowHighRefreshRate(allow);
}

void SpatialEqView::paint(juce::Graphics& g)
{
    g.fillAll(renderer->background());
}

void SpatialEqView::mouseDown(const juce::MouseEvent& event)
{
    const auto firstClickBand = edit.firstClickBand;
    edit = {};
    renderer->orbiting = event.mods.isMiddleButtonDown()
                         && !event.mods.isLeftButtonDown() && !event.mods.isRightButtonDown();
    if (renderer->orbiting)
    {
        renderer->dragStart = renderer->camera();
        return;
    }
    if (!event.mods.isLeftButtonDown() || event.mods.isMiddleButtonDown() || event.mods.isRightButtonDown())
        return;
    if (!bandEdits.add && !bandEdits.select && !bandEdits.remove && !bandEdits.move)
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
        edit.pendingAdd = bandEdits.add && renderer->pointInPlot(event.position).has_value();
        return;
    }

    edit.firstClickBand = hit->index;
    if (bandEdits.move)
    {
        edit.dragBand = hit->index;
        edit.planeZ = hit->z;
        edit.grabOffset = event.position - hit->centre;
    }
    if (bandEdits.select || bandEdits.move || bandEdits.remove)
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
        if (event.mods.isMiddleButtonDown() && !event.mods.isLeftButtonDown() && !event.mods.isRightButtonDown())
            renderer->orbit(renderer->dragStart, event.getOffsetFromDragStart());
        return;
    }
    if (!event.mods.isLeftButtonDown() || event.mods.isMiddleButtonDown() || event.mods.isRightButtonDown())
    {
        edit = {};
        return;
    }
    if (!edit.dragging && event.getDistanceFromDragStart() < dragThreshold)
        return;

    edit.pendingAdd = false;
    edit.firstClickBand = edit.doubleClickBand = -1;
    if (edit.dragBand < 0)
        return;

    edit.dragging = true;
    if (const auto point = renderer->pointOnPlane(event.position - edit.grabOffset, edit.planeZ))
        if (auto move = bandEdits.move)
            move(static_cast<std::size_t>(edit.dragBand), positionAt(point->x), gainAt(point->y));
}

void SpatialEqView::mouseUp(const juce::MouseEvent& event)
{
    renderer->orbiting = false;
    edit.dragging = false;
    edit.dragBand = -1;
    const bool dragged = event.getDistanceFromDragStart() >= dragThreshold;
    if (dragged)
        edit.firstClickBand = edit.doubleClickBand = -1;
    if (!std::exchange(edit.pendingAdd, false) || dragged || event.getNumberOfClicks() != 1
        || renderer->hitMarker(event.position))
        return;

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
