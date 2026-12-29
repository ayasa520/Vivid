"""Check Golden's ctypes GPU declarations against the native capture header."""

import ctypes
import subprocess
import sys

from capture_vivid_scene import DmaBufFormatCap, GpuDevice, GpuDeviceList, bind_abi


def layout_checks(name, struct):
    # Check the array stride as well as individual fields. A reordered field
    # can leave sizeof unchanged while moving every device UUID or name.
    yield f'_Static_assert(sizeof({name}) == {ctypes.sizeof(struct)}, "{name} size");'
    yield f'_Static_assert(_Alignof({name}) == {ctypes.alignment(struct)}, "{name} alignment");'
    for field, kind in struct._fields_:
        offset = getattr(struct, field).offset
        yield f'_Static_assert(offsetof({name}, {field}) == {offset}, "{name}.{field} offset");'
        yield (f'_Static_assert(sizeof((({name} *)0)->{field}) == {ctypes.sizeof(kind)}, '
               f'"{name}.{field} size");')


if __name__ == "__main__":
    library, compiler, *flags = sys.argv[1:]
    source = "\n".join([
        "#include <stddef.h>",
        '#include "vivid_gpu_devices.h"',
        *layout_checks("VividGpuDmaBufFormatCap", DmaBufFormatCap),
        *layout_checks("VividGpuDevice", GpuDevice),
        *layout_checks("VividGpuDeviceList", GpuDeviceList),
    ])
    subprocess.run([compiler, *flags, "-std=c11", "-x", "c", "-fsyntax-only", "-"],
                   input=source, text=True, check=True)
    # Check the same dynamic loader and entry points as a normal capture.
    # Binding the functions requires neither GPU access nor wallpaper data.
    bind_abi(ctypes.CDLL(library))
