#include "Helpers.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

// Interrupts the blocking syscalls of this thread once the timeout passed. It
// repeats, in case the first signal comes right before the syscall.
class Interrupter {
  public:
    explicit Interrupter(int timeoutMs) {
        static std::once_flag once;
        std::call_once(once, [] {
            struct sigaction sa = {};
            sa.sa_handler = [](int) {}; // Without SA_RESTART.
            sigaction(SIGUSR2, &sa, nullptr);
        });
        clock_gettime(CLOCK_MONOTONIC, &mEnd);
        mEnd.tv_sec += timeoutMs / 1000;
        mEnd.tv_nsec += timeoutMs % 1000 * 1000000L;
        if (mEnd.tv_nsec >= 1000000000L) {
            mEnd.tv_sec++;
            mEnd.tv_nsec -= 1000000000L;
        }

        struct sigevent event = {};
        event.sigev_notify = SIGEV_THREAD_ID;
        event.sigev_signo = SIGUSR2;
        event._sigev_un._tid = static_cast<pid_t>(syscall(SYS_gettid));
        if (timer_create(CLOCK_MONOTONIC, &event, &mTimer))
            abort();
        struct itimerspec spec = {};
        spec.it_value = mEnd;
        spec.it_interval.tv_nsec = 20 * 1000000L;
        timer_settime(mTimer, TIMER_ABSTIME, &spec, nullptr);
    }
    ~Interrupter() {
        timer_delete(mTimer);
    }
    bool expired() const {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        return now.tv_sec > mEnd.tv_sec ||
               (now.tv_sec == mEnd.tv_sec && now.tv_nsec >= mEnd.tv_nsec);
    }

  private:
    timer_t mTimer;
    struct timespec mEnd;
};

thread_local std::deque<Event> tPending;

std::vector<Event> parse(const std::vector<std::uint8_t> &buffer,
                         std::size_t size) {
    std::vector<Event> events;
    std::size_t pos = 0;
    while (pos + sizeof(std::uint32_t) <= size) {
        Event event;
        std::memcpy(&event.cmd, &buffer[pos], sizeof(event.cmd));
        pos += sizeof(event.cmd);
        std::size_t argSize = _IOC_SIZE(event.cmd);
        if (pos + argSize > size) {
            ADD_FAILURE() << "read a truncated " << eventName(event.cmd);
            break;
        }
        if (event.cmd == MBR_TRANSACTION || event.cmd == MBR_REPLY)
            std::memcpy(&event.transaction, &buffer[pos], argSize);
        else if (event.cmd == MBR_ACQUIRE || event.cmd == MBR_RELEASE)
            std::memcpy(&event.object, &buffer[pos], argSize);
        pos += argSize;
        events.push_back(event);
    }
    return events;
}

} // namespace

std::string eventName(std::uint32_t cmd) {
    switch (cmd) {
    case MBR_TRANSACTION:          return "MBR_TRANSACTION";
    case MBR_TRANSACTION_COMPLETE: return "MBR_TRANSACTION_COMPLETE";
    case MBR_REPLY:                return "MBR_REPLY";
    case MBR_ACQUIRE:              return "MBR_ACQUIRE";
    case MBR_RELEASE:              return "MBR_RELEASE";
    case MBR_FAILED_REPLY:         return "MBR_FAILED_REPLY";
    case MBR_DEAD_REPLY:           return "MBR_DEAD_REPLY";
    default:                       return "unknown command " + std::to_string(cmd);
    }
}

Commands &Commands::add(std::uint32_t cmd) {
    return raw(&cmd, sizeof(cmd));
}

Commands &Commands::raw(const void *data, std::size_t size) {
    auto *p = static_cast<const std::uint8_t *>(data);
    bytes.insert(bytes.end(), p, p + size);
    return *this;
}

int tryOpen() {
    int fd = ::open("/dev/minibinder", O_RDWR | O_CLOEXEC);
    return fd < 0 ? -errno : fd;
}

Device::Device(std::size_t mapSize) : mFd(tryOpen()) {
    if (mFd < 0) {
        ADD_FAILURE() << "open: " << std::strerror(-mFd);
        return;
    }
    if (!mapSize)
        return;
    void *base = mmap(nullptr, mapSize, PROT_READ, MAP_PRIVATE, mFd, 0);
    if (base == MAP_FAILED) {
        ADD_FAILURE() << "mmap: " << std::strerror(errno);
        return;
    }
    mBase = static_cast<const std::uint8_t *>(base);
    mSize = mapSize;
}

Device::~Device() {
    unmap();
    close();
}

void Device::close() {
    if (mFd >= 0)
        ::close(mFd);
    mFd = -1;
}

void Device::unmap() {
    if (mBase)
        munmap(const_cast<std::uint8_t *>(mBase), mSize);
    mBase = nullptr;
}

std::vector<std::uint8_t> Device::payload(const minib_transaction_data &td) const {
    if (!mBase || td.buffer > mSize || td.size > mSize - td.buffer) {
        ADD_FAILURE() << "the payload is outside the mapping";
        return {};
    }
    return { at(td.buffer), at(td.buffer) + td.size };
}

int Device::ioctl(unsigned long request, void *arg) const {
    return ::ioctl(mFd, request, arg) < 0 ? errno : 0;
}

IoResult Device::writeRead(const Commands &commands, std::uint32_t readSize,
                           int timeoutMs) const {
    std::vector<std::uint8_t> buffer(readSize);
    minib_write_read wr = {};
    wr.write_size = commands.bytes.size();
    wr.write_buffer = reinterpret_cast<std::uintptr_t>(commands.bytes.data());
    wr.read_size = readSize;
    wr.read_buffer = reinterpret_cast<std::uintptr_t>(buffer.data());

    IoResult result;
    {
        Interrupter interrupter(timeoutMs);
        do {
            // After an interruption, wr continues after the commands already
            // written.
            result.error = ioctl(MINIB_WRITE_READ, &wr);
        } while (result.error == EINTR && !interrupter.expired());
    }
    if (result.error == EINTR)
        result.error = ETIMEDOUT;
    result.writeConsumed = wr.write_consumed;
    result.readConsumed = wr.read_consumed;
    if (wr.read_consumed > readSize)
        ADD_FAILURE() << "read_consumed is bigger than read_size";
    else
        result.events = parse(buffer, wr.read_consumed);
    return result;
}

IoResult Device::write(const Commands &commands) const {
    return writeRead(commands, 0);
}

IoResult Device::read(std::uint32_t readSize, int timeoutMs) const {
    return writeRead({}, readSize, timeoutMs);
}

std::optional<Event> Device::next(int timeoutMs) const {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    auto toMs = [](const timespec &t) {
        return t.tv_sec * 1000 + t.tv_nsec / 1000000;
    };
    long end = toMs(now) + timeoutMs;
    while (tPending.empty()) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        long left = end - toMs(now);
        if (left <= 0)
            return std::nullopt;
        IoResult result = read(MINIB_MAX_WRITE_READ_SIZE, static_cast<int>(left));
        if (result.error == ETIMEDOUT)
            return std::nullopt;
        if (result.error) {
            ADD_FAILURE() << "read: " << std::strerror(result.error);
            return std::nullopt;
        }
        tPending.assign(result.events.begin(), result.events.end());
    }
    Event event = tPending.front();
    tPending.pop_front();
    return event;
}

int Device::extendedError() const {
    std::int32_t error = 0;
    int result = ioctl(MINIB_GET_EXTENDED_ERROR, &error);
    EXPECT_EQ(result, 0) << "MINIB_GET_EXTENDED_ERROR";
    return error;
}

minib_object_ref ptr(std::uint64_t pointer) {
    return { .ref = pointer, .type = MINIB_PTR, .__pad = 0 };
}

minib_object_ref handle(std::uint64_t number) {
    return { .ref = number, .type = MINIB_HANDLE, .__pad = 0 };
}

minib_transaction_data transaction(minib_object_ref target, std::uint32_t code,
                                   const std::vector<std::uint8_t> &data,
                                   const std::vector<std::uint32_t> &offsets) {
    minib_transaction_data td = {};
    td.target = target;
    td.code = code;
    td.buffer = reinterpret_cast<std::uintptr_t>(data.data());
    td.size = data.size();
    td.offsets = reinterpret_cast<std::uintptr_t>(offsets.data());
    td.nr_offsets = offsets.size();
    return td;
}

Channel::Channel() : mOwner(getpid()) {
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, mFds))
        abort();
}

Channel::~Channel() {
    ::close(mFds[0]);
    ::close(mFds[1]);
}

int Channel::end() const {
    return mFds[getpid() == mOwner ? 0 : 1];
}

void Channel::send(std::uint64_t value) {
    EXPECT_EQ(::send(end(), &value, sizeof(value), MSG_NOSIGNAL),
              static_cast<ssize_t>(sizeof(value)));
}

std::uint64_t Channel::receive(int timeoutMs) {
    struct pollfd p = { .fd = end(), .events = POLLIN, .revents = 0 };
    std::uint64_t value = 0;
    if (poll(&p, 1, timeoutMs) != 1 || recv(end(), &value, sizeof(value), 0) !=
                                           static_cast<ssize_t>(sizeof(value)))
        ADD_FAILURE() << "nothing arrived on the channel";
    return value;
}

Process::Process(std::function<void()> body) {
    std::fflush(nullptr);
    mPid = fork();
    if (mPid < 0)
        abort();
    if (mPid == 0) {
        tPending.clear();
        body();
        std::fflush(nullptr);
        _exit(testing::Test::HasFailure() ? 1 : 0);
    }
}

Process::~Process() {
    join();
}

void Process::join() {
    if (mPid < 0)
        return;
    int status = 0;
    pid_t pid = mPid;
    mPid = -1;
    waitpid(pid, &status, 0);
    if (WIFSIGNALED(status))
        ADD_FAILURE() << "the child was killed by " << strsignal(WTERMSIG(status));
    else if (WEXITSTATUS(status))
        ADD_FAILURE() << "the child failed";
}

void Process::kill() {
    if (mPid < 0)
        return;
    ::kill(mPid, SIGKILL);
    waitpid(mPid, nullptr, 0);
    mPid = -1;
}
