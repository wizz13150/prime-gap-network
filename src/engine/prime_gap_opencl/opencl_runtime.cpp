#include "opencl_runtime.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define PGN_CL_CALL WINAPI
#else
#include <dlfcn.h>
#define PGN_CL_CALL
#endif

namespace pgn_opencl {
namespace detail {

using ClInt = std::int32_t;
using ClUInt = std::uint32_t;
using ClULong = std::uint64_t;
using ClPlatform = _cl_platform_id*;
using ClDevice = _cl_device_id*;
using ClContext = _cl_context*;
using ClQueue = _cl_command_queue*;
using ClMemory = _cl_mem*;
using ClProgram = _cl_program*;
using ClKernel = _cl_kernel*;
using ClEvent = _cl_event*;
using ContextNotice = void (PGN_CL_CALL *)(const char*, const void*, std::size_t, void*);
using BuildNotice = void (PGN_CL_CALL *)(ClProgram, void*);

constexpr ClInt success = 0;
constexpr ClInt device_not_found = -1;
constexpr ClInt platform_not_found = -1001;
constexpr ClUInt cl_true = 1;
constexpr ClULong device_type_gpu = 1u << 2;
constexpr ClULong queue_profiling_enable = 1u << 1;
constexpr ClULong mem_read_write = 1u << 0;
constexpr ClUInt device_max_work_item_dimensions = 0x1003;
constexpr ClUInt device_max_work_group_size = 0x1004;
constexpr ClUInt device_max_work_item_sizes = 0x1005;
constexpr ClUInt device_max_mem_alloc_size = 0x1010;
constexpr ClUInt device_global_mem_size = 0x101f;
constexpr ClUInt device_local_mem_size = 0x1023;
constexpr ClUInt device_name = 0x102b;
constexpr ClUInt device_vendor = 0x102c;
constexpr ClUInt driver_version = 0x102d;
constexpr ClUInt device_version = 0x102f;
constexpr ClUInt device_vendor_id = 0x1001;
constexpr ClUInt device_host_unified_memory = 0x1035;
constexpr ClUInt device_uuid_khr = 0x106a;
constexpr ClUInt device_pci_bus_info_khr = 0x410f;
constexpr ClUInt device_topology_amd = 0x4037;
constexpr ClUInt device_board_name_amd = 0x4038;
constexpr ClUInt device_compute_capability_major_nv = 0x4000;
constexpr ClUInt device_compute_capability_minor_nv = 0x4001;
constexpr std::intptr_t context_platform = 0x1084;
constexpr ClUInt program_build_log = 0x1183;
constexpr ClUInt profiling_command_start = 0x1282;
constexpr ClUInt profiling_command_end = 0x1283;

class Library {
public:
    Library() {
#if defined(_WIN32)
        handle_ = LoadLibraryExW(L"OpenCL.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!handle_) {
            throw std::runtime_error("Cannot load OpenCL.dll (Windows error " +
                                     std::to_string(GetLastError()) + ")");
        }
#else
        handle_ = dlopen("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!handle_) {
            throw std::runtime_error(std::string("Cannot load libOpenCL.so.1: ") + dlerror());
        }
#endif
    }

    ~Library() {
#if defined(_WIN32)
        FreeLibrary(handle_);
#else
        dlclose(handle_);
#endif
    }

    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    template <typename Function>
    Function bind(const char* name) const {
#if defined(_WIN32)
        const auto address = GetProcAddress(handle_, name);
#else
        const auto address = dlsym(handle_, name);
#endif
        if (!address) {
            throw std::runtime_error(std::string("Missing OpenCL entry point ") + name);
        }
        Function function;
        static_assert(sizeof(function) == sizeof(address));
        std::memcpy(&function, &address, sizeof(function));
        return function;
    }

private:
#if defined(_WIN32)
    HMODULE handle_;
#else
    void* handle_;
#endif
};

struct Api {
    Library library;

#define PGN_CL_FUNCTION(result, name, args) \
    using name##Fn = result (PGN_CL_CALL *) args; \
    const name##Fn name = library.bind<name##Fn>(#name)

    PGN_CL_FUNCTION(ClInt, clGetPlatformIDs, (ClUInt, ClPlatform*, ClUInt*));
    PGN_CL_FUNCTION(ClInt, clGetDeviceIDs, (ClPlatform, ClULong, ClUInt, ClDevice*, ClUInt*));
    PGN_CL_FUNCTION(ClInt, clGetDeviceInfo, (ClDevice, ClUInt, std::size_t, void*, std::size_t*));
    PGN_CL_FUNCTION(ClContext, clCreateContext,
                    (const std::intptr_t*, ClUInt, const ClDevice*, ContextNotice, void*, ClInt*));
    PGN_CL_FUNCTION(ClInt, clReleaseContext, (ClContext));
    PGN_CL_FUNCTION(ClQueue, clCreateCommandQueue, (ClContext, ClDevice, ClULong, ClInt*));
    PGN_CL_FUNCTION(ClInt, clReleaseCommandQueue, (ClQueue));
    PGN_CL_FUNCTION(ClMemory, clCreateBuffer, (ClContext, ClULong, std::size_t, void*, ClInt*));
    PGN_CL_FUNCTION(ClInt, clReleaseMemObject, (ClMemory));
    PGN_CL_FUNCTION(ClProgram, clCreateProgramWithSource,
                    (ClContext, ClUInt, const char**, const std::size_t*, ClInt*));
    PGN_CL_FUNCTION(ClInt, clBuildProgram,
                    (ClProgram, ClUInt, const ClDevice*, const char*, BuildNotice, void*));
    PGN_CL_FUNCTION(ClInt, clGetProgramBuildInfo,
                    (ClProgram, ClDevice, ClUInt, std::size_t, void*, std::size_t*));
    PGN_CL_FUNCTION(ClInt, clReleaseProgram, (ClProgram));
    PGN_CL_FUNCTION(ClKernel, clCreateKernel, (ClProgram, const char*, ClInt*));
    PGN_CL_FUNCTION(ClInt, clReleaseKernel, (ClKernel));
    PGN_CL_FUNCTION(ClInt, clSetKernelArg, (ClKernel, ClUInt, std::size_t, const void*));
    PGN_CL_FUNCTION(ClInt, clEnqueueWriteBuffer,
                    (ClQueue, ClMemory, ClUInt, std::size_t, std::size_t, const void*,
                     ClUInt, const ClEvent*, ClEvent*));
    PGN_CL_FUNCTION(ClInt, clEnqueueReadBuffer,
                    (ClQueue, ClMemory, ClUInt, std::size_t, std::size_t, void*,
                     ClUInt, const ClEvent*, ClEvent*));
    PGN_CL_FUNCTION(ClInt, clEnqueueNDRangeKernel,
                    (ClQueue, ClKernel, ClUInt, const std::size_t*, const std::size_t*,
                     const std::size_t*, ClUInt, const ClEvent*, ClEvent*));
    PGN_CL_FUNCTION(ClInt, clFlush, (ClQueue));
    PGN_CL_FUNCTION(ClInt, clWaitForEvents, (ClUInt, const ClEvent*));
    PGN_CL_FUNCTION(ClInt, clGetEventProfilingInfo,
                    (ClEvent, ClUInt, std::size_t, void*, std::size_t*));
    PGN_CL_FUNCTION(ClInt, clReleaseEvent, (ClEvent));

#undef PGN_CL_FUNCTION
};

void check(ClInt status, const char* operation) {
    if (status != success) {
        throw std::runtime_error(std::string(operation) + " failed (OpenCL error " +
                                 std::to_string(status) + ")");
    }
}

template <auto Function, typename T>
Handle<T> own(T* object, const std::shared_ptr<Api>& api) {
    return Handle<T>(object, {api, [](Api& owner, T* value) noexcept {
        (owner.*Function)(value);
    }});
}

template <typename Value>
Value device_value(const Api& api, ClDevice device, ClUInt parameter) {
    Value value{};
    check(api.clGetDeviceInfo(device, parameter, sizeof(value), &value, nullptr), "clGetDeviceInfo");
    return value;
}

std::string device_string(const Api& api, ClDevice device, ClUInt parameter) {
    std::size_t bytes = 0;
    check(api.clGetDeviceInfo(device, parameter, 0, nullptr, &bytes), "clGetDeviceInfo");
    if (bytes == 0) {
        return {};
    }
    std::string value(bytes, '\0');
    check(api.clGetDeviceInfo(device, parameter, bytes, value.data(), nullptr), "clGetDeviceInfo");
    if (value.back() == '\0') {
        value.pop_back();
    }
    return value;
}

// What an extension answers, or nothing: a driver without it is no error.
std::vector<unsigned char> optional_bytes(const Api& api, ClDevice device, ClUInt parameter) {
    std::size_t bytes = 0;
    if (api.clGetDeviceInfo(device, parameter, 0, nullptr, &bytes) != success || bytes == 0 || bytes > 4096) {
        return {};
    }
    std::vector<unsigned char> value(bytes);
    if (api.clGetDeviceInfo(device, parameter, bytes, value.data(), nullptr) != success) {
        return {};
    }
    return value;
}

std::string compute_capability_nv(const Api& api, ClDevice device) {
    const auto major = optional_bytes(api, device, device_compute_capability_major_nv);
    const auto minor = optional_bytes(api, device, device_compute_capability_minor_nv);
    if (major.size() != sizeof(ClUInt) || minor.size() != sizeof(ClUInt))
        return {};
    ClUInt major_value, minor_value;
    std::memcpy(&major_value, major.data(), sizeof(major_value));
    std::memcpy(&minor_value, minor.data(), sizeof(minor_value));
    return std::to_string(major_value) + "." + std::to_string(minor_value);
}

std::string uuid_text(const std::vector<unsigned char>& bytes) {
    if (bytes.size() != 16 || std::all_of(bytes.begin(), bytes.end(), [](unsigned char one) { return one == 0; })) {
        return {};
    }
    std::string text;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        char pair[3];
        std::snprintf(pair, sizeof(pair), "%02x", bytes[i]);
        text += (i == 4 || i == 6 || i == 8 || i == 10 ? "-" : "");
        text += pair;
    }
    return text;
}

std::string pci_text(const Api& api, ClDevice device) {
    unsigned domain = 0, bus = 0, slot = 0, function = 0;
    if (const auto khr = optional_bytes(api, device, device_pci_bus_info_khr); khr.size() == 4 * sizeof(ClUInt)) {
        ClUInt fields[4];
        std::memcpy(fields, khr.data(), sizeof(fields));
        domain = fields[0], bus = fields[1], slot = fields[2], function = fields[3];
    } else if (const auto amd = optional_bytes(api, device, device_topology_amd); amd.size() >= 24) {
        ClUInt type = 0;
        std::memcpy(&type, amd.data(), sizeof(type));
        if (type != 1) { // 1: PCIe, the only type of cl_amd_device_attribute_query
            return {};
        }
        bus = amd[21], slot = amd[22], function = amd[23];
    } else {
        return {};
    }
    if (domain > 0xffff || bus > 0xff || slot > 0x1f || function > 7) {
        return {};
    }
    char text[16];
    std::snprintf(text, sizeof(text), "%04x:%02x:%02x.%x", domain, bus, slot, function);
    return text;
}

std::string build_log(const Api& api, ClProgram program, ClDevice device) {
    std::size_t bytes = 0;
    if (api.clGetProgramBuildInfo(program, device, program_build_log, 0, nullptr, &bytes) != success ||
        bytes == 0) {
        return {};
    }
    std::string log(bytes, '\0');
    if (api.clGetProgramBuildInfo(program, device, program_build_log, bytes, log.data(), nullptr) != success) {
        return {};
    }
    if (log.back() == '\0') {
        log.pop_back();
    }
    return log;
}

} // namespace detail

using namespace detail;

Runtime::Runtime() : api_(std::make_shared<Api>()) {
    const auto& api = *api_;
    ClUInt platform_count = 0;
    const ClInt status = api.clGetPlatformIDs(0, nullptr, &platform_count);
    if (status == platform_not_found) {
        return;
    }
    check(status, "clGetPlatformIDs");
    if (platform_count == 0) {
        return;
    }
    std::vector<ClPlatform> platforms(platform_count);
    check(api.clGetPlatformIDs(platform_count, platforms.data(), nullptr), "clGetPlatformIDs");
    for (const ClPlatform platform : platforms) {
        ClUInt device_count = 0;
        const ClInt result = api.clGetDeviceIDs(platform, device_type_gpu, 0, nullptr, &device_count);
        if (result == device_not_found) {
            continue;
        }
        check(result, "clGetDeviceIDs");
        if (device_count == 0) {
            continue;
        }
        std::vector<ClDevice> ids(device_count);
        check(api.clGetDeviceIDs(platform, device_type_gpu, device_count, ids.data(), nullptr), "clGetDeviceIDs");
        const auto known = static_cast<std::ptrdiff_t>(devices_.size());
        for (const ClDevice id : ids) {
            Device device{};
            device.platform_ = platform;
            device.id_ = id;
            device.name = device_string(api, id, device_name);
            device.vendor = device_string(api, id, device_vendor);
            device.driver = device_string(api, id, driver_version);
            device.version = device_string(api, id, device_version);
            device.local_mem_bytes = device_value<ClULong>(api, id, device_local_mem_size);
            device.max_alloc_bytes = device_value<ClULong>(api, id, device_max_mem_alloc_size);
            device.global_mem_bytes = device_value<ClULong>(api, id, device_global_mem_size);
            device.max_work_group_size = device_value<std::size_t>(api, id, device_max_work_group_size);
            std::vector<std::size_t> item_sizes(device_value<ClUInt>(api, id, device_max_work_item_dimensions));
            if (item_sizes.empty()) {
                throw std::runtime_error("OpenCL device reports zero work-item dimensions");
            }
            check(api.clGetDeviceInfo(id, device_max_work_item_sizes, item_sizes.size() * sizeof(std::size_t),
                                      item_sizes.data(), nullptr), "clGetDeviceInfo");
            device.max_work_group_size = std::min(device.max_work_group_size, item_sizes.front());
            device.vendor_id = device_value<ClUInt>(api, id, device_vendor_id);
            if (device.vendor_id == 0x10de)
                device.compute_capability = compute_capability_nv(api, id);
            const auto unified = optional_bytes(api, id, device_host_unified_memory);
            device.discrete = unified.size() == sizeof(ClUInt) &&
                std::all_of(unified.begin(), unified.end(), [](unsigned char one) { return one == 0; });
            device.uuid = uuid_text(optional_bytes(api, id, device_uuid_khr));
            device.pci_bus = pci_text(api, id);
            // AMD calls its cards gfx1100; the name on the box is asked apart.
            if (const auto board = optional_bytes(api, id, device_board_name_amd);
                device.vendor_id == 0x1002 && !board.empty()) {
                const std::string name(reinterpret_cast<const char*>(board.data()),
                                       static_cast<std::size_t>(std::find(board.begin(), board.end(), 0) - board.begin()));
                if (!name.empty()) device.name = name;
            }
            devices_.push_back(std::move(device));
        }
        drop_shared_identities(devices_.begin() + known, devices_.end());
    }
}

Queue::Queue(const Runtime& runtime, const Device& device)
    : device_(device.id_), max_alloc_bytes_(device.max_alloc_bytes) {
    const auto& api = *runtime.api_;
    const std::intptr_t properties[] = {context_platform, reinterpret_cast<std::intptr_t>(device.platform_), 0};
    ClInt status = success;
    const auto context = api.clCreateContext(properties, 1, &device_, nullptr, nullptr, &status);
    check(status, "clCreateContext");
    context_ = own<&Api::clReleaseContext>(context, runtime.api_);
    const auto queue = api.clCreateCommandQueue(context_.get(), device_, queue_profiling_enable, &status);
    check(status, "clCreateCommandQueue");
    queue_ = own<&Api::clReleaseCommandQueue>(queue, runtime.api_);
}

Buffer Queue::buffer(std::size_t bytes) const {
    if (bytes == 0 || bytes > max_alloc_bytes_) {
        throw std::runtime_error("OpenCL buffer size is outside the device allocation limit");
    }
    const auto& api = context_.get_deleter().api;
    ClInt status = success;
    const auto buffer = api->clCreateBuffer(context_.get(), mem_read_write, bytes, nullptr, &status);
    check(status, "clCreateBuffer");
    return Buffer(own<&Api::clReleaseMemObject>(buffer, api), bytes);
}

Program Queue::build(std::string_view source, const char* options) const {
    if (source.empty()) {
        throw std::runtime_error("OpenCL kernel source is empty");
    }
    const auto& api = context_.get_deleter().api;
    const char* text = source.data();
    const std::size_t bytes = source.size();
    ClInt status = success;
    const auto raw = api->clCreateProgramWithSource(context_.get(), 1, &text, &bytes, &status);
    check(status, "clCreateProgramWithSource");
    auto program = own<&Api::clReleaseProgram>(raw, api);
    status = api->clBuildProgram(program.get(), 1, &device_, options, nullptr, nullptr);
    if (status != success) {
        throw std::runtime_error("clBuildProgram failed (OpenCL error " + std::to_string(status) + ")\n" +
                                 build_log(*api, program.get(), device_));
    }
    return Program(std::move(program));
}

Kernel Program::kernel(const char* name) const {
    const auto& api = program_.get_deleter().api;
    ClInt status = success;
    const auto kernel = api->clCreateKernel(program_.get(), name, &status);
    check(status, "clCreateKernel");
    return Kernel(own<&Api::clReleaseKernel>(kernel, api));
}

void Kernel::argument(unsigned index, std::size_t bytes, const void* value) const {
    const auto& api = kernel_.get_deleter().api;
    check(api->clSetKernelArg(kernel_.get(), index, bytes, value), "clSetKernelArg");
}

void Kernel::buffer(unsigned index, const Buffer& value) const {
    const auto buffer = value.memory_.get();
    argument(index, sizeof(buffer), &buffer);
}

void Kernel::local(unsigned index, std::size_t bytes) const {
    argument(index, bytes, nullptr);
}

void Queue::write(const Buffer& buffer, const void* data, std::size_t bytes, std::size_t offset) const {
    if (offset > buffer.bytes_ || bytes > buffer.bytes_ - offset) {
        throw std::runtime_error("OpenCL write exceeds the buffer size");
    }
    if (bytes != 0) {
        const auto& api = queue_.get_deleter().api;
        check(api->clEnqueueWriteBuffer(queue_.get(), buffer.memory_.get(), cl_true, offset, bytes, data,
                                       0, nullptr, nullptr), "clEnqueueWriteBuffer");
    }
}

void Queue::read(const Buffer& buffer, void* data, std::size_t bytes, std::size_t offset) const {
    readBuffer(queue_.get(), buffer, data, bytes, offset, nullptr);
}

EventProfile Queue::readIndependent(const Buffer& buffer, void* data, std::size_t bytes, std::size_t offset) {
    if (!bytes)
        return {};
    const auto& api = queue_.get_deleter().api;
    if (!read_queue_) {
        ClInt status = success;
        const auto queue = api->clCreateCommandQueue(context_.get(), device_, queue_profiling_enable, &status);
        check(status, "clCreateCommandQueue for reads");
        read_queue_ = own<&Api::clReleaseCommandQueue>(queue, api);
    }
    ClEvent raw = nullptr;
    readBuffer(read_queue_.get(), buffer, data, bytes, offset, &raw);
    return Event(own<&Api::clReleaseEvent>(raw, api)).wait();
}

void Queue::readBuffer(ClQueue queue, const Buffer& buffer, void* data, std::size_t bytes,
                       std::size_t offset, ClEvent* event) const {
    if (offset > buffer.bytes_ || bytes > buffer.bytes_ - offset) {
        throw std::runtime_error("OpenCL read exceeds the buffer size");
    }
    if (bytes != 0) {
        const auto& api = queue_.get_deleter().api;
        check(api->clEnqueueReadBuffer(queue, buffer.memory_.get(), cl_true, offset, bytes, data,
                                       0, nullptr, event), "clEnqueueReadBuffer");
    }
}

Event Queue::enqueue(const Kernel& kernel, std::size_t global, std::size_t local) const {
    if (global == 0 || local == 0 || global % local != 0) {
        throw std::runtime_error("Invalid OpenCL work-group geometry");
    }
    const auto& api = queue_.get_deleter().api;
    ClEvent raw = nullptr;
    check(api->clEnqueueNDRangeKernel(queue_.get(), kernel.kernel_.get(), 1, nullptr, &global, &local,
                                      0, nullptr, &raw), "clEnqueueNDRangeKernel");
    return Event(own<&Api::clReleaseEvent>(raw, api));
}

void Queue::flush() const {
    const auto& api = queue_.get_deleter().api;
    check(api->clFlush(queue_.get()), "clFlush");
}

EventProfile Event::wait() const {
    const auto& api = event_.get_deleter().api;
    const auto raw = event_.get();
    check(api->clWaitForEvents(1, &raw), "clWaitForEvents");
    EventProfile profile{};
    check(api->clGetEventProfilingInfo(raw, profiling_command_start, sizeof(profile.start), &profile.start, nullptr),
          "clGetEventProfilingInfo(start)");
    check(api->clGetEventProfilingInfo(raw, profiling_command_end, sizeof(profile.end), &profile.end, nullptr),
          "clGetEventProfilingInfo(end)");
    if (profile.end < profile.start) {
        throw std::runtime_error("OpenCL event timestamps are out of order");
    }
    return profile;
}

} // namespace pgn_opencl
