#include "camera.hpp"

#include <larod.h>
#include <vdo-error.h>
#include <vdo-stream.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <poll.h>
#include <stdexcept>
#include <sys/mman.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Status = std::function<void(const std::string&)>;
constexpr size_t side = 300;
constexpr auto model_file = "model/pets.tflite";
constexpr auto backend = "a9-dlpu-tflite";

[[noreturn]] void system_failure(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

struct LarodError {
    larodError* error = nullptr;
    ~LarodError() { if (error) larodClearError(&error); }

    [[noreturn]] void fail(const char* operation) const {
        throw std::runtime_error(std::string(operation) + ": " +
                                 (error ? error->msg : "larod did not return a result"));
    }
};

// The chip can be powering up on either load or execution. Only this error
// is transient. On other errors the caller can start a completely new session.
template<class Operation>
bool with_power(std::atomic_bool& stop, const Status& status, const char* name, Operation call) {
    for (int tries = 0; !stop.load(); ++tries) {
        LarodError err;
        if (call(&err.error)) return true;
        if (!err.error || err.error->code != LAROD_ERROR_POWER_NOT_AVAILABLE || tries >= 20)
            err.fail(name);
        if (!tries) status("Waiting for the ARTPEC-9 DLPU to power up");
        std::this_thread::sleep_for(250ms);
    }
    return false;
}

// Keep all larod handles on this thread. The service owns the descriptors
// returned by larodGetTensorFd for its allocated tensors.
struct Session {
    int file = -1;
    larodConnection* conn = nullptr;
    larodModel* model = nullptr;
    larodTensor** inputs = nullptr;
    larodTensor** outputs = nullptr;
    size_t n_in = 0, n_out = 0;
    larodJobRequest* job = nullptr;

    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() {
        if (job) larodDestroyJobRequest(&job);
        if (inputs) larodDestroyTensors(conn, &inputs, n_in, nullptr);
        if (outputs) larodDestroyTensors(conn, &outputs, n_out, nullptr);
        if (model) {
            larodDeleteModel(conn, model, nullptr);
            larodDestroyModel(&model);
        }
        if (conn) larodDisconnect(&conn, nullptr);
        if (file >= 0) close(file);
    }

    bool start(std::atomic_bool& stop, const Status& status) {
        file = open(model_file, O_RDONLY | O_CLOEXEC);
        if (file < 0) system_failure(model_file);
        LarodError err;
        if (!larodConnect(&conn, &err.error)) err.fail("Connecting to larod");
        auto* device = larodGetDevice(conn, backend, 0, &err.error);
        if (!device) err.fail("Selecting a9-dlpu-tflite");
        status("Loading the ARTPEC-9 DLPU model. First start can take several minutes.");
        if (!with_power(stop, status, "Loading the pet model", [&](larodError** error) {
                model = larodLoadModel(conn, file, device, LAROD_ACCESS_PRIVATE,
                                       "Pet Detection Lab", nullptr, error);
                return model != nullptr;
            }) || stop.load()) return false;

        constexpr uint32_t flags = LAROD_FD_PROP_READWRITE | LAROD_FD_PROP_MAP;
        inputs = larodAllocModelInputs(conn, model, flags, &n_in, nullptr, &err.error);
        if (!inputs) err.fail("Allocating the model input");
        outputs = larodAllocModelOutputs(conn, model, flags, &n_out, nullptr, &err.error);
        if (!outputs) err.fail("Allocating model outputs");
        if (n_in != 1 || n_out != 4)
            throw std::runtime_error("Expected one RGB input and four SSD outputs");
        job = larodCreateJobRequest(model, inputs, n_in, outputs, n_out, nullptr, &err.error);
        if (!job) err.fail("Creating the inference job");
        return true;
    }
};

struct Mapping {
    void* base = MAP_FAILED;
    uint8_t* data = nullptr;
    size_t size = 0;
    size_t row = 0, pixel = 0;

    Mapping() = default;
    Mapping(const Mapping&) = delete;
    Mapping& operator=(const Mapping&) = delete;
    ~Mapping() { if (base != MAP_FAILED) munmap(base, size); }

    // In larod pitches[i] spans the entire dimension i, including padding.
    // For the NHWC input this makes pitches[2] the row and [3] the pixel.
    void map(larodTensor* tensor, std::initializer_list<size_t> shape, bool input = false) {
        LarodError err;
        const auto type = larodGetTensorDataType(tensor, &err.error);
        if (type == LAROD_TENSOR_DATA_TYPE_INVALID) err.fail("Reading tensor type");
        if (type != (input ? LAROD_TENSOR_DATA_TYPE_UINT8 : LAROD_TENSOR_DATA_TYPE_FLOAT32))
            throw std::runtime_error("Expected uint8 pixels and float32 SSD results");
        const auto* dims = larodGetTensorDims(tensor, &err.error);
        if (!dims) err.fail("Reading tensor shape");
        if (dims->len != shape.size() || !std::equal(shape.begin(), shape.end(), dims->dims))
            throw std::runtime_error("Model tensor shape differs from SSD MobileNet V2");
        const auto* stride = larodGetTensorPitches(tensor, &err.error);
        if (!stride) err.fail("Reading tensor pitches");
        if (stride->len && stride->len != shape.size())
            throw std::runtime_error("Inconsistent tensor pitches");

        size_t span = input ? 1 : sizeof(float);
        for (size_t i = dims->len; i-- > 0;) {
            const size_t required = span * dims->dims[i];
            span = stride->len ? stride->pitches[i] : required;
            if (span < required || span > 16 * 1024 * 1024)
                throw std::runtime_error("Invalid tensor stride");
            if (i == 3) pixel = span;
            if (i == 2) row = span;
        }
        const int fd = larodGetTensorFd(tensor, &err.error);
        if (fd < 0) err.fail("Getting a tensor descriptor");
        if (!larodGetTensorFdSize(tensor, &size, &err.error)) err.fail("Reading tensor capacity");
        const int64_t offset = larodGetTensorFdOffset(tensor, &err.error);
        if (offset < 0) err.fail("Getting tensor offset");
        if (size > 32 * 1024 * 1024 || size < span || size_t(offset) > size - span)
            throw std::runtime_error("Tensor does not fit its allocated buffer");
        const int protection = input ? PROT_READ | PROT_WRITE : PROT_READ;
        base = mmap(nullptr, size, protection, MAP_SHARED, fd, 0);
        if (base == MAP_FAILED) system_failure("Mapping tensor memory");
        data = static_cast<uint8_t*>(base) + offset;
        if (input) std::memset(data, 0, span);
    }
};

struct Tensors {
    Mapping input, boxes, classes, scores, count;

    explicit Tensors(const Session& session) {
        input.map(session.inputs[0], {1, side, side, 3}, true);
        boxes.map(session.outputs[0], {1, 20, 4});
        classes.map(session.outputs[1], {1, 20});
        scores.map(session.outputs[2], {1, 20});
        count.map(session.outputs[3], {1});
    }

    RawFrame result() const {
        RawFrame frame{};
        for (size_t i = 0; i < std::size(frame.boxes); ++i)
            std::memcpy(frame.boxes[i], boxes.data + i * boxes.row, sizeof frame.boxes[i]);
        std::memcpy(frame.classes, classes.data, sizeof frame.classes);
        std::memcpy(frame.scores, scores.data, sizeof frame.scores);
        std::memcpy(&frame.count, count.data, sizeof frame.count);
        return frame;
    }
};

// Precompute pixel-center sampling once per stream. Bilinear interpolation
// stretches the whole frame so normalized SSD coordinates map directly to VDO.
struct Sample {
    size_t lo, hi;
    unsigned weight;
};
using Samples = std::array<Sample, side>;

Samples sampling(size_t length, size_t step) {
    Samples points{};
    for (size_t i = 0; i < side; ++i) {
        const size_t pos = (2 * i + 1) * length - side;
        const size_t lo = pos / (2 * side);
        const auto weight = unsigned((pos % (2 * side)) * 256 / (2 * side));
        points[i] = {lo * step, std::min(lo + 1, length - 1) * step, weight};
    }
    return points;
}

void resize_rgb(const uint8_t* source, const Samples& xs, const Samples& ys, Mapping& input) {
    for (size_t y = 0; y < side; ++y) {
        const auto& v = ys[y];
        const auto* a = source + v.lo;
        const auto* b = source + v.hi;
        auto* target = input.data + y * input.row;
        for (const auto& u : xs) {
            for (size_t c = 0; c < 3; ++c) {
                const unsigned top = a[u.lo + c] * (256 - u.weight) + a[u.hi + c] * u.weight;
                const unsigned bot = b[u.lo + c] * (256 - u.weight) + b[u.hi + c] * u.weight;
                target[c] = uint8_t((top * (256 - v.weight) + bot * v.weight + 32768) >> 16);
            }
            target += input.pixel;
        }
    }
}

struct VideoError {
    GError* error = nullptr;
    ~VideoError() { g_clear_error(&error); }
    [[noreturn]] void fail(const char* operation) const {
        throw std::runtime_error(std::string(operation) + ": " +
                                 (error ? error->message : "VDO did not return a result"));
    }
};

using MapPtr = std::unique_ptr<VdoMap, decltype(&g_object_unref)>;
struct Camera {
    VdoStream* stream = nullptr;
    int fd = -1;
    size_t required = 0;
    Samples xs{}, ys{};

    Camera() = default;
    Camera(const Camera&) = delete;
    Camera& operator=(const Camera&) = delete;
    ~Camera() {
        if (stream) {
            vdo_stream_stop(stream);
            g_object_unref(stream);
        }
    }

    void start(int rate, VdoPair32u resolution) {
        VideoError err;
        MapPtr settings(vdo_map_new(), g_object_unref);
        auto* cfg = settings.get();
        if (!cfg) err.fail("Creating VDO settings");
        vdo_map_set_uint32(cfg, "channel", 1);
        vdo_map_set_uint32(cfg, "format", VDO_FORMAT_RGB);
        vdo_map_set_pair32u(cfg, "resolution", resolution);
        vdo_map_set_double(cfg, "framerate", rate);
        vdo_map_set_uint32(cfg, "buffer.count", 2);
        vdo_map_set_uint32(cfg, "buffer.access", VDO_BUFFER_ACCESS_CPU_RD);
        vdo_map_set_boolean(cfg, "socket.blocking", false);
        vdo_map_set_string(cfg, "overlays", "off");
        vdo_map_set_string(cfg, "image.fit", "crop");
        stream = vdo_stream_new(cfg, nullptr, &err.error);
        if (!stream) err.fail("Creating the VDO RGB stream on channel 1");
        fd = vdo_stream_get_fd(stream, &err.error);
        if (fd < 0) err.fail("Getting the VDO stream descriptor");
        if (!vdo_stream_start(stream, &err.error)) err.fail("Starting VDO");
        MapPtr info(vdo_stream_get_info(stream, &err.error), g_object_unref);
        if (!info) err.fail("Reading VDO stream information");
        const size_t width = vdo_map_get_uint32(info.get(), "width", 0);
        const size_t height = vdo_map_get_uint32(info.get(), "height", 0);
        const size_t pitch = vdo_map_get_uint32(info.get(), "pitch", 0);
        if (vdo_map_get_uint32(info.get(), "format", VDO_FORMAT_RGB) != VDO_FORMAT_RGB ||
            width < side || height < side || width > 4096 || height > 4096 || pitch < width * 3)
            throw std::runtime_error("VDO returned an incompatible RGB frame layout");
        required = (height - 1) * pitch + width * 3;
        xs = sampling(width, 3);
        ys = sampling(height, pitch);
    }

    bool read(Mapping& input) {
        pollfd event{fd, POLLIN, 0};
        const int ready = poll(&event, 1, 250);
        if (ready < 0 && errno != EINTR) system_failure("Polling VDO");
        if (ready <= 0) return false;
        if (event.revents & (POLLHUP | POLLERR | POLLNVAL))
            throw std::runtime_error("VDO stream disconnected");
        VideoError err;
        auto release = [this](VdoBuffer* b) { vdo_stream_buffer_unref(stream, &b, nullptr); };
        std::unique_ptr<VdoBuffer, decltype(release)> buf(
            vdo_stream_get_buffer(stream, &err.error), release);
        if (!buf) {
            if (g_error_matches(err.error, VDO_ERROR, VDO_ERROR_NO_DATA)) return false;
            err.fail("Reading a VDO frame");
        }
        auto* frame = vdo_buffer_get_frame(buf.get());
        if (!frame || !vdo_buffer_is_contiguous(buf.get()) ||
            vdo_buffer_get_capacity(buf.get()) < required || vdo_frame_get_size(frame) < required)
            throw std::runtime_error("Incomplete or noncontiguous VDO RGB frame");
        auto* src = static_cast<const uint8_t*>(vdo_buffer_get_data(buf.get()));
        if (!src) err.fail("Mapping a VDO frame");
        resize_rgb(src, xs, ys, input);
        auto* buffer = buf.release();
        if (!vdo_stream_buffer_unref(stream, &buffer, &err.error))
            err.fail("Returning the VDO frame");
        return true;
    }
};

std::unique_ptr<Camera> open_camera(int rate, const Status& status) {
    auto open_rgb = [rate](VdoPair32u resolution) {
        auto camera = std::make_unique<Camera>();
        camera->start(rate, resolution);
        return camera;
    };
    try {
        return open_rgb({640, 360});
    } catch (const std::runtime_error& first) {
        // A channel's available RGB resolutions depend on its capture mode.
        // Release the first stream before asking VDO for a second resolution.
        status("Retrying RGB capture at 1280 × 720");
        try {
            return open_rgb({1280, 720});
        } catch (const std::runtime_error& second) {
            throw std::runtime_error(std::string("640x360: ") + first.what() +
                                     ", 1280x720: " + second.what());
        }
    }
}
}  // namespace

void run_camera(std::atomic_bool& stop,
                std::function<int()> fps,
                std::function<void(const RawFrame&)> on_frame,
                std::function<void(const std::string&)> on_status) {
    if (stop.load()) return;
    Session session;
    if (!session.start(stop, on_status)) return;
    Tensors tensors(session);
    while (!stop.load()) {
        const int rate = fps();
        if (rate == 0) {
            on_status("Detection paused");
            while (!stop.load() && fps() == 0) std::this_thread::sleep_for(200ms);
            continue;
        }
        if (rate < 1 || rate > 10) throw std::runtime_error("Invalid analysis frame rate");
        on_status("Starting RGB capture on channel 1");
        auto camera = open_camera(rate, on_status);
        auto deadline = Clock::now() + 10s;
        while (!stop.load() && fps() == rate) {
            if (!camera->read(tensors.input)) {
                if (Clock::now() >= deadline) throw std::runtime_error("VDO frame timeout");
                continue;
            }
            if (!with_power(stop, on_status, "Running pet detection", [&](larodError** error) {
                    return larodRunJob(session.conn, session.job, error);
                })) return;
            if (!stop.load()) on_frame(tensors.result());
            deadline = Clock::now() + 10s;
        }
    }
}
