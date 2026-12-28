#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

struct _cl_platform_id;
struct _cl_device_id;
struct _cl_context;
struct _cl_command_queue;
struct _cl_mem;
struct _cl_program;
struct _cl_kernel;
struct _cl_event;

namespace pgn_opencl {
namespace detail {

struct Api;

template <typename T>
struct Release {
    std::shared_ptr<Api> api;
    void (*release)(Api&, T*) noexcept = nullptr;

    void operator()(T* object) const noexcept { release(*api, object); }
};

template <typename T>
using Handle = std::unique_ptr<T, Release<T>>;

} // namespace detail

struct Device {
    std::string name;
    std::string vendor;
    std::string driver;
    std::string version;
    std::string compute_capability;
    std::uint64_t local_mem_bytes;
    std::uint64_t max_alloc_bytes;
    std::uint64_t global_mem_bytes;
    std::size_t max_work_group_size;
    std::uint32_t vendor_id = 0;
    bool discrete = false;   // its own memory, not the one of the processor
    std::string uuid;        // empty when the driver does not give one
    std::string pci_bus;     // dddd:bb:dd.f, or empty

private:
    friend class Runtime;
    friend class Queue;
    _cl_platform_id* platform_ = nullptr;
    _cl_device_id* id_ = nullptr;
};

// One driver names each card once. An identity that two of its cards share (the PCI domain that AMD does not give, one
// UUID for a whole model) names neither: they lose it, and no work can go to the wrong one.
template <typename Iterator>
void drop_shared_identities(Iterator first, Iterator last) {
    for (const auto field : {&Device::uuid, &Device::pci_bus}) {
        for (auto one = first; one != last; ++one) {
            const std::string identity = (*one).*field;
            bool shared = false;
            for (auto other = one + 1; !identity.empty() && other != last; ++other) {
                if ((*other).*field == identity) {
                    ((*other).*field).clear();
                    shared = true;
                }
            }
            if (shared) {
                ((*one).*field).clear();
            }
        }
    }
}

class Runtime {
public:
    Runtime();
    const std::vector<Device>& devices() const noexcept { return devices_; }

private:
    friend class Queue;
    std::shared_ptr<detail::Api> api_;
    std::vector<Device> devices_;
};

class Buffer {
private:
    friend class Kernel;
    friend class Queue;
    Buffer(detail::Handle<_cl_mem> memory, std::size_t bytes)
        : memory_(std::move(memory)), bytes_(bytes) {}

    detail::Handle<_cl_mem> memory_;
    std::size_t bytes_;
};

class Kernel {
public:
    template <typename T>
    void scalar(unsigned index, const T& value) const {
        static_assert(std::is_arithmetic_v<T> && !std::is_same_v<T, bool>);
        argument(index, sizeof(value), &value);
    }

    void buffer(unsigned index, const Buffer& value) const;
    void local(unsigned index, std::size_t bytes) const;

private:
    friend class Program;
    friend class Queue;
    explicit Kernel(detail::Handle<_cl_kernel> kernel) : kernel_(std::move(kernel)) {}
    void argument(unsigned index, std::size_t bytes, const void* value) const;

    detail::Handle<_cl_kernel> kernel_;
};

class Program {
public:
    Kernel kernel(const char* name) const;

private:
    friend class Queue;
    explicit Program(detail::Handle<_cl_program> program) : program_(std::move(program)) {}

    detail::Handle<_cl_program> program_;
};

struct EventProfile {
    std::uint64_t start, end;

    double milliseconds() const { return static_cast<double>(end - start) / 1'000'000.0; }
};

class Event {
public:
    EventProfile wait() const;

private:
    friend class Queue;
    explicit Event(detail::Handle<_cl_event> event) : event_(std::move(event)) {}

    detail::Handle<_cl_event> event_;
};

class Queue {
public:
    Queue(const Runtime& runtime, const Device& device);

    Buffer buffer(std::size_t bytes) const;
    Program build(std::string_view source, const char* options) const;
    void write(const Buffer& buffer, const void* data, std::size_t bytes, std::size_t offset = 0) const;
    void read(const Buffer& buffer, void* data, std::size_t bytes, std::size_t offset = 0) const;
    EventProfile readIndependent(const Buffer& buffer, void* data, std::size_t bytes, std::size_t offset);
    Event enqueue(const Kernel& kernel, std::size_t global, std::size_t local) const;
    void flush() const;

private:
    void readBuffer(_cl_command_queue* queue, const Buffer& buffer, void* data,
                    std::size_t bytes, std::size_t offset, _cl_event** event) const;
    _cl_device_id* device_;
    std::uint64_t max_alloc_bytes_;
    detail::Handle<_cl_context> context_;
    detail::Handle<_cl_command_queue> queue_;
    detail::Handle<_cl_command_queue> read_queue_;
};

} // namespace pgn_opencl
