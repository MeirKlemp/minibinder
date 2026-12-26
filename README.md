# minibinder

A small clone of Android's [Binder](https://source.android.com/docs/core/architecture/hidl/binder-ipc), the system Android uses for communication between processes.

It has two parts:

- **Driver** – a Linux kernel module in C that moves data between processes through `/dev/minibinder`.
- **Library** – a C++ library on top of the driver, so a program can call a function in another process almost like a normal function call.

I built it to learn how Binder works inside the kernel: how it handles memory, threads, object references and security.

> **Status: work in progress.** The driver and the C++ library work. Tests are still missing, see the [roadmap](#roadmap).

## Features

Driver:

- One `ioctl` (`MINIB_WRITE_READ`) for sending and receiving commands, like Binder's `BINDER_WRITE_READ`.
- Each process maps a receive buffer with `mmap`. The driver copies the data **once**, straight into the receiver's buffer.
- Transactions and replies. The sender gets an error if the reply fails or the target process is already dead.
- Object references between processes (pointers and handles), with reference counting.
- A context manager (service manager) that other processes use to find services.
- Thread pool support (enter and exit looper).
- The kernel attaches the sender's **PID and EUID** to every transaction, so a service can check who is calling, and the caller can't fake it.
- A debugfs file (`/sys/kernel/debug/minibinder`) that prints the driver's internal state.

Library:

- `Binder`: inherit from it to write a service. Objects in other processes are called through the same interface.
- `Parcel`: reads and writes integers, strings, binders, your own types, other parcels, and arrays of all of these, nested to any depth.
- `Services`: registers, finds and lists services by name.
- Binders are kept alive for as long as another process, or a parcel, uses them.

## Build and run

You need a Linux kernel source tree to build the module against.

```sh
make KDIR=/path/to/linux        # driver, library and samples
sudo insmod driver/minibinder.ko   # creates /dev/minibinder
```

Then run the samples, each in its own terminal. `ServiceManager` has to run as root, because the driver only lets a process with `CAP_SYS_ADMIN` become the context manager:

```sh
sudo ./samples/ServiceManager
./samples/PongService
./samples/Call --list
./samples/Call PongService 0 i32 -5 u16.. 5 3 3 . str.. hello world .
```

`Call` calls any service from the command line and prints its reply. `./samples/Call --help` lists the argument types.

Other useful targets: `make driver`, `make lib`, `make samples`, `make check-format`.

## Example (C++ library)

A service that sends back whatever it receives:

```cpp
class PongService : public Binder {
    std::unique_ptr<Parcel> transact(uint32_t code, std::unique_ptr<Parcel> data,
                                     uint32_t flags) override {
        std::cout << "call from " << ThreadContext::callingUid() << ':'
                  << ThreadContext::callingPid() << std::endl;
        return data;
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

- [ ] syzkaller
- [ ] Benchmarks that prove the single copy is faster than a normal buffer copy
- [ ] Tests
- [ ] Run the library and the samples under Valgrind
- [ ] Death notifications
- [ ] Maybe: sharing files between processes

## License

GPL-2.0. See [LICENSE](LICENSE).
