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

## Choosing a presentation path

The daemon makes two separate choices for each output. In its
`negotiated DMA-BUF` message, `path` describes the allocation and `relay`
describes how the consumer may use it. For example, two devices can agree
on a GPU-native layout while the consumer still needs a private texture.

Every consumer advertises `shadow-copy-v1` in `dmabufCaps.relayModes`.
To offer direct import, it also advertises `direct-import-v1`, sets
`direct: true` on each supported fourcc, modifier and plane count tuple,
and lists its supported release transports in `directReleaseCaps`. The
daemon intersects those transports with the negotiated sync capabilities.
Peers that omit these fields continue to use a private copy.

On the same GPU the daemon prefers native layouts, then linear layouts.
Within either class it prefers a tuple with direct import. The buffer
pool needs at least two slots so a new frame can replace the displayed
one. Outputs sharing a live pool negotiate against its actual layout.
Cross-device sharing uses the host-visible linear copy path.

`BIND_BUFFERS.presentationPath` is either `shadow-copy` or `direct-import`.
Direct import permits the consumer to retain a slot for presentation.
If a real import or the output geometry fails, it can still copy using
the same release contract. Consumer logs report this fallback.

| Consumer | Direct path | Copy fallback |
| --- | --- | --- |
| GNOME | A Wayland subsurface uses the compositor's DMA-BUF feedback, viewporter and DRM syncobj timelines. Straight alpha requires color representation support. | Vulkan copies to a texture owned by the GTK paintable. |
| KDE | Qt Quick samples a persistent EGL or Vulkan texture per slot. Vulkan needs Qt's actual render queue and queue family. | A private OpenGL or Vulkan texture holds the frame. |
| Layer shell | A Wayland subsurface uses the same explicit sync path and an opaque view of the format for the background layer. | EGL draws the frame into the layer surface. |
| X11 | Unavailable | EGL copies the frame into a private texture per monitor. The consumer releases the producer slot after that draw and can repaint the texture on Expose or desktop icon changes even when playback is paused. |

Direct import removes the consumer's extra image copy. The compositor
still decides how to compose the desktop. The scene renderer independently
checks whether the exported image supports all required render operations.
When the graph clears its result every frame, compatible passes can draw
or resolve MSAA directly into that slot. A scene that can retain its
previous contents, including one with scripts that can change the clear
state, keeps a private result. With `WESCENE_TRACE_RENDER_COMMANDS=1`
in a diagnostic build, the final pass reports `present-direct`,
`present-copy` or `present-blit` for a conversion or resize.

### Video decoder surfaces

For CUDA playback, Vivid asks decoders that expose `num-output-surfaces`
for automatic pool sizing. The allocation query includes the appsink queue
and every upload slot that may still be reading a decoded frame. This lets
the conversion kernel read NV12 or P010 surfaces directly when the decoder
can lend them. Under pressure the decoder may still copy a frame. If the
decoder cannot start or export its first frame, Vivid retries the decoder's
default mode before moving to the next decoder.

The upload fence covers both the CUDA kernel and the Vulkan transfer from
the shared RGBA buffer into the output image. Vivid retains the decoded
buffer until that work completes and drains pending reads before stopping
the decoder. Only the output image needs to stay alive through display
release. Direct presentation removes the consumer copy independently of
the video conversion and transfer.

Decoder retries share the same Vulkan device and upload slots. A fence
timeout defers reuse of the slot. An unsupported fence export can fall back
to a local wait. Device loss, a failed queue drain or a terminal submission
error stops frame production even on the first frame. The worker reports
the failing operation to the daemon so it can retire the pool.

### Verifying a path

1. Check the daemon's `negotiated DMA-BUF` message for the output, relay,
   DRM nodes, format, modifier and release transport. Match the generation
   to the consumer's bind message.
2. For GNOME and layer shell, check for `presenting direct Wayland DMA-BUF`.
   A short `WAYLAND_DEBUG=client` trace shows a fresh release point at each
   commit. On KDE, inspect the Qt Quick backend and check for a fallback
   during pool import or native texture creation.
3. To separate rendering from presentation, use `VIVID_GPU_PROFILE=1`
   with the diagnostic scene renderer. The GPU pass times cover the scene
   command buffer. Consumer and compositor work run in other processes.
   Disable command and protocol traces when measuring frame intervals.

At a fixed refresh rate, compare CPU time and GPU memory as well as frame
intervals. One full RGBA8 copy reads and writes eight bytes per pixel, so
its nominal traffic is `width × height × 8 × frames per second`. Compression,
caching and overlapping queues affect the observed cost.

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

### Keeping a displayed frame

During direct presentation the last frame can remain visible indefinitely,
including when playback is paused. Wayland receives a per-slot acquire
timeline and a fresh release timeline for each commit. Qt Quick keeps the
texture and token together until the scene graph replaces or retires it.
Its release fence covers all preceding samples on the render queue.
Skipped frames can still return their token immediately.

Each output retains a reference to its latest published frame in a
multi-buffer pool. This keeps the slot and its acquire fence readable after
a shadow copy has finished. Cloned outputs share the same delivery.
Replacing the frame or unbinding the pool drops the output's reference.

When a pause races with frame production, the daemon keeps the newest
unpublished frame in the worker queue as a replacement.
Resuming playback wakes the route to send that frame even if the ring is
full. Discarded frames still wait for earlier releases on the ordered
timeline. The worker can reuse the old slot only after every reader finishes.

The daemon watches each recipient independently. Binary syncobjs require
working DRM event notifications. A reply endpoint can instead supply a
GPU fence that the daemon watches after receiving the reply. Sending a
replacement or ending the generation starts a bounded wait for any older
token. A submitted completion fence also has a bounded wait. Other outputs
continue to make progress while a display holds its current frame.

Disconnecting a client cannot prove that the GPU has stopped sampling.
If ownership is unresolved at the unbind barrier, the daemon retires that
pool without signaling the missing point or reusing its storage. A stalled
direct release disables direct negotiation for the affected output until
it disconnects.

### Wallpaper screenshots

When `WELCOME.features` includes `wallpaper-screenshot-v1`, a controller
can send `GET_SCREENSHOT` with a request ID and optional `displayKey`.
The daemon defaults to the primary output and allows one capture at a time.
It prepares the readback device off the main thread, then checks that the
output and generation still match before retaining the latest delivery.
During a transition this delivery points to the compositor's published slot.

The reader waits for the acquire fence. For a host-visible linear image
it brackets the mapped read with DMA-BUF synchronization. Other layouts
use a Vulkan transfer on the selected device. Once the copy completes, the
reader releases the delivery before encoding the private pixels as PNG.
The `SCREENSHOT` control reply carries the dimensions and display key, with
one sealed, read-only file descriptor attached to its first byte. Errors
carry no descriptor. The WebUI streams the file to the HTTP client.

### Wallpaper transitions

When the selected project changes, the daemon duplicates the last published
image's DMA-BUF at the outgoing worker's quiesce barrier. That worker exits
before the image is read. The next worker negotiates its normal pool. A
short-lived Vulkan compositor imports both sets of images and exports a
temporary display generation with the new pool's format and modifier.

The compositor waits for the incoming acquire fence before copying a frame.
It keeps the latest completed pixels on the GPU so the transition can advance
at display cadence even if playback is paused or the wallpaper is static.
The daemon publishes a composed slot only after its submission fence signals.
Each slot stays busy until its publication, display and screenshot references
are released. A failed release retires the slot. No worker timeline point is associated
with these temporary images.

At the end of the animation the daemon binds the worker pool, forwards the
held worker frame with its acquire fence and retires the temporary generation.
Another wallpaper change during the animation uses the last published
composite as its starting image. If composition or import is unavailable,
the daemon switches directly to the worker pool. A rejected temporary bind
does not blacklist the worker's modifier.

### Returning a release

For a DRM token the consumer can pass the syncobj to the compositor, import
its completion `sync_file` into the syncobj or signal it directly after
completion. The daemon waits on the corresponding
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
