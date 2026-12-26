# minibinder

A small clone of Android's [Binder](https://source.android.com/docs/core/architecture/hidl/binder-ipc), the system Android uses for communication between processes.

It has two parts:

- **Driver** – a Linux kernel module in C that moves data between processes through `/dev/minibinder`.
- **Library** – a C++ library on top of the driver, so a program can call a function in another process almost like a normal function call.

I built it to learn how Binder works inside the kernel: how it handles memory, threads, object references and security.

> **Status: work in progress.** The driver works. The C++ library is in the [`cpplib`](../../tree/cpplib) branch and is almost done. The `main` branch still has the older C library.

## Features

- One `ioctl` (`MINIB_WRITE_READ`) for sending and receiving commands, like Binder's `BINDER_WRITE_READ`.
- Each process maps a receive buffer with `mmap`. The driver copies the data **once**, straight into the receiver's buffer.
- Transactions and replies. The sender gets an error if the reply fails or the target process is already dead.
- Object references between processes (pointers and handles), with reference counting.
- A context manager (service manager) that other processes use to find services.
- Thread pool support (enter and exit looper).
- The kernel attaches the sender's **PID and EUID** to every transaction, so a service can check who is calling, and the caller can't fake it.
- A debugfs file (`/sys/kernel/debug/minibinder`) that prints the driver's internal state.

## Build and run

You need a Linux kernel source tree to build the module against.

```sh
make KDIR=/path/to/linux        # driver, library, tests and samples
sudo insmod driver/minibinder.ko   # creates /dev/minibinder
```

Then run the samples, each in its own terminal:

```sh
./samples/service_manager
./samples/pong_service
./samples/transact [code] [message]
```

Other useful targets: `make driver`, `make lib`, `make tests`, `make samples`, `make check-format`.

## Example (C++ library)

A service that sends back whatever it receives (from the `cpplib` branch):

```cpp
class PongService : public Binder {
    std::unique_ptr<Parcel> transact(uint32_t code, std::unique_ptr<Parcel> data,
                                     uint32_t flags) override {
        std::cout << "call from " << ThreadContext::callingUid() << ':'
                  << ThreadContext::callingPid() << std::endl;
        return std::move(data);
    }
};

int main() {
    ProcessState::startThreadPool();
    auto pong = Binder::create<PongService>();
    Services::registerService("PongService", pong);
    ThreadContext::enterThreadPool();
}
```

## Roadmap

- [ ] Finish the C++ library and merge it into `main`
- [ ] syzkaller
- [ ] Benchmarks that prove the single copy is faster than a normal buffer copy
- [ ] Tests
- [ ] Death notifications
- [ ] Maybe: sharing files between processes

## License

GPL-2.0. See [LICENSE](LICENSE).
