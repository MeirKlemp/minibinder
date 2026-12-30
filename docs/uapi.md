# The minibinder driver interface

What `/dev/minibinder` promises to the processes that use it. The structs and
command numbers are in `include/uapi/minibinder.h`. This file is the contract: if the
driver behaves differently, the driver is wrong.

## Terms

- **Object**: something a process offers to others, named by a pointer in that process
  (`MINIB_PTR`). The driver never dereferences the pointer.
- **Handle**: the number another process uses for that object (`MINIB_HANDLE`). It only
  has a meaning in the process that received it.
- **Handle 0**: the context manager, in every process.
- **Looper**: a thread that takes transactions sent to its process.
- **Dead process**: one whose connection was closed, see below.

## Opening and closing

- Any user can open the device. A process can have it open once: another `open` fails
  with `EBUSY`. `dup` is allowed.
- The connection belongs to the process that opened it. A forked child can use the
  inherited fd for ioctls. Its threads then act as more threads of that connection: they
  share its objects and handles, and `sender_pid` is the process that opened the device.
  `sender_euid` is the child's own.
  They can't read payloads, as the child has no mapping. The child can also open the
  device itself, which gives it a connection of its own.
- The connection closes when the last copy of the fd is closed and the process has no
  mapping of the buffer left. Exiting does both. Copies of the fd that forked children
  inherited count too, so the connection outlives its process until they close them or
  exit.
- Closing any copy of the fd, also when a process that has one exits, makes the threads of
  the connection return from their reads, exactly like `MINIB_RETURN_FROM_LOOPER`. So a
  thread that is blocked in a read doesn't keep the connection open. If other copies
  remain, nothing else changes and the threads can read again.
- When it closes, callers waiting for the process get `MBR_DEAD_REPLY`, see "Errors". Its
  handles are released, also those in payloads that it didn't free or didn't read.
- It stops being the context manager before any caller can read that `MBR_DEAD_REPLY`, so
  then `MINIB_SET_CTX_MANAGER` can succeed.

## Mapping the receive buffer

Payloads arrive in a buffer that the process maps with `mmap`. Before it is mapped, and
after `munmap`, the process can only receive transactions and replies of size 0. Whoever
sends it anything bigger gets `EINVAL`, see "Errors".

- Only the process that opened the device can map it. In any other process, such as a
  forked child using the inherited fd, `mmap` fails with `EINVAL`.
- A forked child doesn't inherit the mapping. The address isn't mapped in the child.
- The offset must be 0 and the length at most 1 MB, otherwise `EINVAL`.
- The mapping is read-only. `PROT_WRITE` fails with `EPERM`, and it can't be made
  writable later with `mprotect`.
- It can be mapped once per connection. Another `mmap` fails with `EBUSY`, even after
  `munmap`.
- Reading a page that never held a payload raises `SIGBUS`.

## ioctls

All of them fail with `EFAULT` on a bad pointer, and unknown ones with `ENOTTY`.

- `MINIB_GET_VERSION`: fills in `abi_version`. The other fields are 0 for now.
- `MINIB_PING`: sets `out` to `in + 1`.
- `MINIB_SET_CTX_MANAGER`: makes an object of the caller the context manager.
  - `EPERM` without `CAP_SYS_ADMIN`.
  - `EINVAL` if `ref` is 0 or the type isn't `MINIB_PTR`.
  - `EBUSY` if there is a living context manager, even the caller itself.
  - On success, the calling thread will read an `MBR_ACQUIRE` for the object.
- `MINIB_GET_EXTENDED_ERROR`: the reason for the last `MBR_FAILED_REPLY` or
  `MBR_DEAD_REPLY` of the calling thread, as a negative errno, or 0. Reading it doesn't
  clear it. It is only valid until the thread writes its next command.
- `MINIB_RETURN_FROM_LOOPER`: makes every thread of the process that has used the device
  return from its current read, or from its next `MINIB_WRITE_READ` if it isn't reading,
  even if that one only writes. Several calls before that count as one.
  The read succeeds, possibly with nothing in it. This includes threads that wait for a
  reply, which can simply read again.
- `MINIB_THREAD_EXIT`: the calling thread is done with the device. Call it before the
  thread exits, as the driver doesn't notice that by itself: whoever waits for the thread
  would wait until the connection closes. Takes no argument and always succeeds, also for
  a thread that never used the device.
  - The transaction it was handling, if any, ends with `MBR_DEAD_REPLY` for its caller. If
    the thread is itself waiting for a reply, its caller gets that only once the reply is
    sent or fails.
  - Transactions sent to this thread that it didn't read end with `MBR_DEAD_REPLY` too.
  - Replies to it are dropped. Whoever sends one still reads `MBR_TRANSACTION_COMPLETE`.
  - Its unread `MBR_ACQUIRE`s and `MBR_RELEASE`s go to the loopers of the process.
  - Payloads it received stay until freed. Any thread of the process can free them.
  - If the thread uses the device again it starts over, and isn't a looper.
- `MINIB_WRITE_READ`: below.

## MINIB_WRITE_READ

Writes commands (`MBC_*`), then reads commands (`MBR_*`). Each is a `__u32` command
followed directly by its struct, if it has one. A size of 0 skips that half. A size over
`MINIB_MAX_WRITE_READ_SIZE` fails with `EINVAL` and does nothing.

### Writing

- Commands run in order, starting `write_consumed` bytes into the buffer.
  `write_consumed` then points after the last command that ran.
- If a command is refused, the ioctl fails, `write_consumed` points at that command, the
  commands before it stay done, and nothing is read:
  - `ENOTTY`: unknown command.
  - `EINVAL`: the struct doesn't fit in the rest of the buffer, or the 1 to 3 bytes that
    are left are too few for a command.
  - `EFAULT`: the buffer can't be read.
- If `write_consumed` is bigger than `write_size`, the ioctl fails with `EINVAL` and does
  nothing.
- A transaction that can't be sent, or a reply with nothing to answer, is not an ioctl
  failure. The thread reads an `MBR_FAILED_REPLY` or `MBR_DEAD_REPLY`. Writing stops after
  that command, and nothing more is written until the thread has read the error.

### Reading

- Blocks until there is something to read. `read_consumed` is the number of bytes read.
- One read can return several commands. An `MBR_TRANSACTION` or `MBR_REPLY` is always the
  last one in it.
- A successful read can be empty. Read again.
- If the next command doesn't fit and nothing was read, fails with `ENOSPC`. The command
  stays queued. If something was read, it succeeds with what did fit.
- A `read_size` of 1 to 3 always fails with `ENOSPC`, without blocking. The commands
  in the same ioctl are still written.
- A signal interrupts it, with `EINTR` or a restart. Restarting doesn't repeat commands
  that were already written.

## Transactions

`MBC_TRANSACTION` calls an object. The caller reads:

1. `MBR_TRANSACTION_COMPLETE`, once it is sent.
2. `MBR_REPLY`, or `MBR_FAILED_REPLY` or `MBR_DEAD_REPLY` if there won't be a reply.

If it can't be sent, the caller reads only the error, without the complete.

The target is a handle, or a pointer to an object of the calling process that the driver
already knows. A process can call its own objects. The calling thread itself then reads
the transaction, after its `MBR_TRANSACTION_COMPLETE`. The same goes for the reply.

### Who receives it

- Usually any looper of the target process. `MBC_ENTER_LOOPER` and `MBC_EXIT_LOOPER` make
  the calling thread a looper or stop it.
- If a thread of the target process is waiting for a reply further up the same chain of
  calls, that thread receives it. So A can call B, and B can call back into A's waiting
  thread.

### What it receives

- `target`: the object's own pointer, with type `MINIB_PTR`.
- `code` and `flags`: as sent. The driver gives them no meaning.
- `sender_pid` and `sender_euid`: filled in by the driver. What the sender wrote there is
  ignored.
- `buffer` and `offsets`: positions in the mapping, not pointers. `buffer` is aligned to
  8 bytes. `offsets` might not be aligned if `size` isn't a multiple of 4.
- `size` and `nr_offsets`: as sent. Any `size` is allowed, aligned or not.

With `size` 0 there is no payload, and `buffer` arrives exactly as the sender wrote it.
It can carry a number, and doesn't need to be freed.

### Replying

- `MBC_REPLY` answers the last transaction the thread received and hasn't answered yet.
  `target` is ignored, and arrives as zeros. The other fields work as in a transaction.
- The thread that replies reads `MBR_TRANSACTION_COMPLETE`.
- That is also what it reads if the reply can't be delivered, for whatever reason: the
  payload can't be read, has a bad object or is too big for the caller's buffer, or the
  caller is dead. The caller, if alive, reads `MBR_FAILED_REPLY` with the reason from
  "Errors".
- With nothing to answer, or while waiting for a reply itself, the thread that replies
  reads `MBR_FAILED_REPLY` with `EINVAL`.

### Errors

`MBR_DEAD_REPLY`, always with `ESRCH`:

- The target's process is dead, or dies before it replies. If the thread that handles the
  transaction was itself waiting for a reply, the caller gets this only once that call
  ends too, so a chain of calls always ends from its last one.
- The thread that handles the transaction calls `MINIB_THREAD_EXIT` before it replies.
- The target is handle 0 and there is no context manager.

`MBR_FAILED_REPLY`:

- `EINVAL`: the target is unknown or has a bad type.
- `EINVAL`: the payload and its offsets are together bigger than the receiver's mapping,
  or it has none, also after `munmap`.
- `ENOSPC`: the receiver's buffer has no room right now.
- `EFAULT`: `buffer` or `offsets` can't be read.
- `EPROTO`: the thread is already waiting for a reply.
- `ENOSPC`: the thread is already part of 64 unfinished transactions. A call to its own
  process counts twice, once for each side.
- Any error from "Objects in a payload".

## Objects in a payload

A payload can carry `struct minib_object_ref`s. `offsets` points to an array of
`nr_offsets` `__u32`s, each the position of one of them in the payload, in increasing
order. If any of them is bad, nothing is delivered:

- `EINVAL`: `nr_offsets` isn't 0 but `size` is.
- `EFAULT`: the ref isn't fully inside the payload.
- `EINVAL`: the offset isn't a multiple of 8.
- `EINVAL`: the offsets aren't in increasing order, or two refs are the same or overlap.
- `EINVAL`: the type is unknown, or it is a `MINIB_PTR` of 0.
- `EINVAL`: the handle is unknown, its process is dead, or it is handle 0 and there is no
  context manager.

The driver rewrites each ref for the receiver:

- An object of the receiver becomes its own pointer, `MINIB_PTR`.
- Any other object becomes a handle in the receiver, `MINIB_HANDLE`. As long as the
  receiver uses that handle, the same object always gets the same one.
- Handle 0 stays handle 0, unless the receiver is the context manager.
- When the context manager sends its own object as a `MINIB_PTR`, the receiver gets a
  normal handle and not 0. It keeps meaning that object when the context manager is
  replaced.

## Freeing buffers

`MBC_FREE_BUFFER` takes the `buffer` value of a received transaction or reply. It frees
the payload and drops the references in it. The receiver must free every payload with a
size over 0. An unknown buffer is ignored, and so is a payload that wasn't read yet.

## References

The driver tells a process when others use its objects:

- `MBR_ACQUIRE`: somebody started using the object. Keep it alive, and answer with
  `MBC_ACQUIRE_DONE`.
- `MBR_RELEASE`: nobody uses it anymore. Never sent before the `MBC_ACQUIRE_DONE`.

A thread that sends an object for the first time, or for the first time since its
`MBR_RELEASE`, reads its `MBR_ACQUIRE` before the `MBR_TRANSACTION_COMPLETE`. Otherwise a
looper of the process reads them. That includes an `MBR_RELEASE` that had to wait for the
`MBC_ACQUIRE_DONE`, whichever thread wrote that.

If nobody uses the object anymore by the time the `MBR_ACQUIRE` would be read, for example
because the transaction failed, the process reads neither of the two.

An object is in use while a payload that wasn't freed refers to it, while somebody
acquired it, or while it is the context manager.

- `MBC_ACQUIRE` and `MBC_RELEASE` add and drop a reference to a handle, or to an object of
  the process itself. To keep a handle after freeing the payload it came in, acquire it
  first.
- A handle with no references left is gone, and using it is an error.
- Acquiring or releasing something unknown, or releasing more than was acquired, is
  ignored. The driver logs it, but not as a kernel warning.
- For handle 0, both do nothing.
- An unknown type fails the ioctl with `EINVAL`.
- `MBC_ACQUIRE_DONE` that no `MBR_ACQUIRE` is waiting for fails the ioctl with `EINVAL`.
  An `MBR_ACQUIRE` starts waiting when it is read.

## What libminibinder does with this

- `Parcel` needs a size that is a multiple of 4. A service that receives another size
  frees the payload and replies with the error `-EINVAL`, without calling the binder. A
  caller that receives such a reply gets a parcel with the error `-EINVAL`.

- `Parcel` keeps its offsets in increasing order, whatever order the binders were written
  in.
- A thread that used the library calls `MINIB_THREAD_EXIT` when it exits.

## Not specified

Don't depend on these, and don't test them:

- Unmapping only a part of the buffer.
- What a freed payload's memory contains.
- Which handle numbers are used, other than 0.
- Which looper gets a transaction.
- Which error is reported when several apply.
- The debugfs file and the log messages.
