# DMA-BUF frame synchronization

A DMA-BUF shares pixel storage. Each frame also needs two ordering guarantees.

* **Acquire** tells the consumer when the producer's writes have finished.
* **Release** tells the producer when it may overwrite the slot. A cloned frame
  must be released by every output that received it.

The display transport negotiates these separately. The renderer process has
its own ordered release timeline. Only completed display releases advance it.

## Device selection

Vivid uses the Vulkan device UUID to identify the GPU. A DRM node is accepted
when the kernel device numbers match Vulkan's DRM properties or its full PCI
address matches the Vulkan PCI properties. A GPU without either mapping can
still export DMA-BUFs if it has a nonzero device UUID and Vulkan external
memory FD and DMA-BUF support. The device selector then takes the form
`uuid:<32 lowercase hex digits>`. An explicit UUID continues to work when a
verified node becomes available.

The daemon opens a verified node when available. An explicit
`VIVID_DRM_RENDER_NODE` overrides the daemon's release device. An inaccessible
override is an error. It cannot enable syncobj support in a driver. The GBM
diagnostic allocator still requires an open node belonging to the selected
GPU. The Vulkan renderer and display transport work without a separate DRM
open when their respective capabilities allow it.

The daemon logs its GPU selector, open node and available release transports.
Set `G_MESSAGES_DEBUG=all` to include the DRM and PCI mapping diagnostics.
The Vulkan blitter logs its actual acquire and release primitives. Device
selection and synchronization use capabilities independently of the vendor.

## Display connection

A consumer includes the following strings in `dmabufCaps.syncCaps`. The
daemon selects the release transport once per output generation and reports
it in `BIND_BUFFERS.syncMode`.

| Capability | Contract |
| --- | --- |
| `explicit-sync-fd` | Accept an acquire `sync_file`. Required for all display frames. |
| `acquire-ready` | Accept an omitted acquire FD when the producer has already established completion. |
| `drm-syncobj-release` | Accept a shareable binary DRM syncobj as the release token. Preferred when supported by both peers. |
| `sync-file-release` | Accept a one-shot reply endpoint as the release token. |

The legacy contract is `explicit-sync-fd+drm-syncobj-release`. Its ordinary
frame has flags zero and two FDs. A daemon with binary syncobjs can provide a
permanently signaled acquire `sync_file` to older receivers for synchronous
frames. The portable contract is `explicit-sync-fd+sync-file-release`. A
daemon without binary syncobjs requires both `acquire-ready` and
`sync-file-release` in addition to `explicit-sync-fd`. An incompatible
connection receives a capability error before any buffers are published.

The 36-byte `FRAME_READY` body keeps the existing display protocol version.
The flags determine the exact SCM_RIGHTS layout. Each token belongs to one
recipient of one frame.

| Flags | Descriptors in order |
| --- | --- |
| 0 | acquire `sync_file`, binary syncobj |
| `FRAME_ACQUIRE_READY` (1) | binary syncobj |
| `FRAME_RELEASE_SYNC_FILE` (2) | acquire `sync_file`, reply endpoint |
| Both (3) | reply endpoint |

The consumer imports the acquire FD as a temporary Vulkan semaphore or an
EGL native fence when supported. Otherwise the toolkit's event loop watches
it for readability and checks the resulting fence status with
`SYNC_IOC_FILE_INFO`. Even a failed fence can wake the event loop.
Superseded frames that never reached the GPU are skipped and acknowledged
immediately. A missing acquire FD is valid only with `FRAME_ACQUIRE_READY`.

A submitted copy may release the source as soon as the consumer exports its
completion fence. Vulkan prefers a binary semaphore and can also export a
`VkFence` with `VK_KHR_external_fence_fd`. A successful SYNC_FD export
resets the Vulkan synchronization primitive. The copy ring keeps the exported
fence FD until it can recycle the corresponding resources. When no completion
fence can be exported, the consumer must establish completion locally before
acknowledging the release.

### Returning a release

For a DRM token the consumer imports the copy's `sync_file` into the syncobj
or signals it directly after completion. The daemon waits on the corresponding
handle. `BIND_BUFFERS.render-node` echoes the consumer's probed
`dmabufCaps.renderNode` for this import. Only legacy peers that omitted the
node receive the daemon's path. `producerRenderNode` identifies the allocator
and can be different from either release device.

For a reply token the consumer sends one SOCK_SEQPACKET message on the
received FD and closes it. The message has a one-byte body.

| Byte | SCM_RIGHTS | Meaning |
| --- | --- | --- |
| 0 | none | Frame skipped or work already complete |
| 1 | one `sync_file` | The daemon waits for this GPU fence |

The one-shot endpoint keeps release traffic independent of the toolkit's
display outbox. The daemon validates the packet and checks the status of the
returned fence with `SYNC_IOC_FILE_INFO`. A failed, malformed, missing or
timed-out release cannot advance the worker timeline. The affected pool goes
through the normal quiesce and unbind barrier. A delayed failure from a
previous renderer instance cannot invalidate its replacement.

## Renderer connection

The worker advertises exactly one release timeline transport in
`FORMAT_CAPS`. If `INIT` specifies a node and the worker can use DRM timeline
syncobjs on it, the worker exports a syncobj. Otherwise it exports a
nonblocking `eventfd`. For UUID-only `INIT`, a matching worker may report a
locally discovered node in `READY` without requiring the daemon to open it.
The daemon coalesces completed points into the highest contiguous prefix
and writes only the increase to the counter. This counter is private to the
daemon and worker. It never carries pending GPU work or crosses the display
connection.

The independent `ACQUIRE_READY` capability is confirmed in
`NEGOTIATE_BUFFERS.sync_mode`. A worker can then set `FRAME_ACQUIRE_READY`
and send zero FDs on the private renderer connection after synchronous work.

See the generated [display protocol](protocols-reference.md) and
[renderer protocol](renderer-protocol-reference.md) for field layouts.
