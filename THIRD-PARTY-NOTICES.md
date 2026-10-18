# Third-Party Notices

BOZ Vita is licensed as a whole under GPL-3.0-only. The repository also contains
or links components distributed under compatible licenses. Those components
retain their original copyright and license notices.

## Inherited Vita port code — MIT License

Several compatibility and utility files, the packaged Android compatibility
fixtures (`extras/cpuinfo`, `extras/meminfo`, and `extras/urandom`), and the
generic LiveArea assets under `extras/livearea/` come from the Vita Android
port boilerplate and its contributors. The inherited material was provided
under this license:

> The MIT License (MIT)
>
> Copyright (C) 2021 Andy Nguyen  
> Copyright (C) 2021-2022 Rinnegatamante  
> Copyright (C) 2022-2024 Volodymyr Atamanenko
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all
> copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

The affected files retain their author headers where present.

## PowerVR PVRTC decompressor — MIT License

`source/boz/pvrt-dec.cpp` and `source/boz/pvrt-dec.h` contain material derived
from the PowerVR SDK and Vita3K:

> Copyright (c) Imagination Technologies Ltd.
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all
> copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

## SHA-1 implementation

`lib/sha1/sha1.c` and `lib/sha1/sha1.h` retain the original attribution to Brad
Conte and the original "as is" disclaimer in their source headers.

## VitaGL and linked libraries

`vitagl/` is a Git submodule maintained by the VitaGL project. Its GPL/LGPL
license texts are included in the submodule as `COPYING` and `COPYING.LESSER`.
The release target generates an LGPL relink kit containing the application
object, the exact VitaGL source snapshot, the VitaGL archive, and relink/package
instructions.

Additional VitaSDK libraries linked by the application retain their upstream
licenses. The generated relink kit includes the applicable LGPL license texts
and component notices. The kubridge header and link stub are supplied by the
supported VitaSDK toolchain and are not vendored in this repository.

## Multiplayer server dependencies

The multiplayer server uses Go and `github.com/cxmcc/tiger`. Their notices are
retained verbatim in:

- `tools/boz_multiplayer_server/licenses/GO.txt`
- `tools/boz_multiplayer_server/licenses/TIGER.txt`
