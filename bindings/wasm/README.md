# NeoH5 in JavaScript (WebAssembly)

Read and write HDF5 and JData `.pmat` files in web pages and in Node.js. This is the same library as the C and
Python versions, compiled with Emscripten, with an interface for JavaScript:

- **Files of any size.** `openRemote` reads a URL or a File in parts. Only what is needed is downloaded, and
  files may be larger than 4 GB.
- **No server needed.** Pages can make and change files, and offer them for download.
- **Fast.** Compression runs on several threads where the page allows it.

## Build

You need [Emscripten](https://emscripten.org) (tested with 7.0.5), or Docker:

```shell
make wasm                            # with em++ on the PATH
sh bindings/wasm/build.sh docker     # or in the image emscripten/emsdk
```

This makes `bindings/wasm/dist`:

| file | what it is |
|---|---|
| `neoh5-api.js` | the JavaScript interface; always needed |
| `neoh5.js`, `neoh5.wasm` | the library on one thread: every page, and Node.js 18 or later. 990 kB, 370 kB as gzip |
| `neoh5-mt.js`, `neoh5-mt.wasm` | the library with threads: Node.js, and pages that are [cross-origin isolated](#threads) |

`OPT=-Oz make wasm` makes `neoh5.wasm` half as large (520 kB, 220 kB as gzip), and slower.

## First steps

In a web page:

```html
<script src="neoh5.js"></script>
<script src="neoh5-api.js"></script>
<script>
(async () => {
  const h5 = await neoh5.init();
  const f = await h5.openRemote('scan.h5');
  const image = await f.get('subject/image');
  const slice = await image.read([null, null, 5]);
  console.log(slice.shape, slice.data);
  await f.close();
})();
</script>
```

In Node.js:

```js
const neoh5 = require('./bindings/wasm/dist/neoh5-api.js');

(async () => {
  const h5 = await neoh5.init({ threads: true });

  const f = h5.create('scan.h5');                 // a name that ends in .pmat makes a JData file
  const image = new Float32Array(200 * 300 * 100);
  f.create('subject/image', image, { shape: [200, 300, 100], chunks: [50, 50, 50], compression: 'gzip', shuffle: true })
    .setAttr('unit', 'mm');
  f.create('subject/name', 'volunteer 1');
  const bytes = f.bytes();                        // the file, as a Uint8Array
  f.close();

  const g = h5.open(bytes);
  console.log(g.get('subject').keys());           // [ 'image', 'name' ]
  const d = g.get('subject/image');
  console.log(d.shape, d.dtype, d.attrs.unit);    // [ 200, 300, 100 ] float32 mm
  const part = d.read([0, [10, 20], null]);       // one plane, ten rows
  console.log(part.shape);                        // [ 10, 100 ]
  g.close();
  process.exit();
})();
```

## Open and make files

| call | what it does |
|---|---|
| `await neoh5.init({ threads, locateFile, module })` | loads the library. `threads`: `true`, or how many. `locateFile`: where the `.wasm` file is, as in Emscripten |
| `h5.open(bytes, { mode, name })` | opens an ArrayBuffer or Uint8Array. `mode: 'r+'` allows changes; `bytes()` then gives the changed file |
| `h5.open(path, { mode })` | in Node.js, opens a file on the disk; changes go to the disk |
| `h5.create(name)` | a new file, in memory. In Node.js, a name with a folder (`'./a.h5'`) makes a file on the disk |
| `await h5.openRemote(source, options)` | opens a URL, a File, a Blob, or `{ size, read(offset, length) }` for reading in parts |
| `f.bytes()` | the content of the file. Call it before `close()` |
| `f.flush()`, `f.close()` | write what is pending; close the file and all objects from it |
| `h5.copy(object, group, name)` | copies a group or dataset to another file, also between HDF5 and `.pmat` |
| `h5.threads(n)`, `h5.cache(bytes)` | the number of threads; the memory for decoded chunks of each file |

Errors are thrown as `NeoH5Error`.

A file that links to others finds them by name: open those first with `h5.open(bytes, { name: 'part0.h5' })`. They stay
until `h5.remove('part0.h5')`.

## Groups and datasets

A file is also its root group. Groups have

- `keys()`, `has(path)`, `get(path)`;
- `group(path)`, which makes a group;
- `create(path, value, options)`, which makes a dataset;
- `delete(path)`;
- `link(path, target, file)`: another name for an object, or a link to a path, in another file if `file` is given.

Datasets have `shape`, `maxshape`, `chunks`, `dtype`, `names` (of an enumeration), and

- `read(selection)`, `write(value, selection)`, `resize(shape)`.

A selection lists, for each dimension, `null` (all), an index, or `[start, stop, step]`. An index removes its dimension,
and negative numbers count from the end: `d.read([-1, [0, 10], null])`.

Groups and datasets have `attrs` (all attributes, as an object), `attr(name)`, `setAttr(name, value, dtype)` and
`deleteAttr(name)`.

The options of `create` are `shape`, `dtype`, `chunks`, `maxshape` (`null` for a dimension without limit), `compression`
(`'gzip'`, `'lzf'`, or a level from 0 to 9), `shuffle`, `fletcher32`, `nbit`, `scaleoffset`, `fillvalue` and `nativeComplex`. With
the value `null`, they describe a dataset to fill later.

## Values

`read` gives an `NDArray`, which has `data`, `shape` and `dtype`, in row-major order. A dataset or attribute that holds one value
gives just that value.

| in the file | `dtype` | `data` |
|---|---|---|
| integers | `int8` to `uint64` | the typed array; 64-bit integers are BigInts |
| floating-point numbers | `float32`, `float64` | the typed array |
| true and false | `bool` | `Uint8Array` of 0 and 1 |
| complex numbers | `complex64`, `complex128` | typed array, with a real and an imaginary part in turn |
| text | `string` | `Array` of strings |
| records | `record` | an object with an `NDArray` for each member |
| lists of varying length | `list` | `Array` of typed arrays |
| opaque data, references | `opaque`, `reference` | the bytes |

To write, give a number, string, boolean, BigInt, typed array, nested list (`[[1, 2], [3, 4]]`), or `new h5.NDArray(data, shape, dtype)`.
Numbers and lists of numbers are stored as `float64` unless `dtype` says otherwise. Records and lists of varying length can be
read and copied, but not written from JavaScript.

## Reading in parts

The objects of `openRemote` have the same methods for reading, but each gives a Promise, and attributes are
`await d.attrs()`. `f.stats` tells how many requests were made, and for how many bytes.

- The web server must support Range requests, as most do. Otherwise the whole file is downloaded.
- For a file on another site, that server must allow requests from your page (CORS), and name `Content-Range` in
  `Access-Control-Expose-Headers`. Without the second, the whole file is downloaded.
- A `.pmat` file is always read whole.
- Options: `pageSize` (bytes of the smallest request, 65536), `cacheBytes` (memory for downloaded parts, 256 MB), and
  `fetch` (options for `fetch`, such as headers).

## Threads

Browsers allow threads only on a page that is cross-origin isolated, which takes two headers from your web server:

```
Cross-Origin-Opener-Policy: same-origin
Cross-Origin-Embedder-Policy: require-corp
```

Load `neoh5-mt.js` in place of `neoh5.js` and call `neoh5.init({ threads: true })`. To suit every page, load both, and use
`neoh5.init({ threads: crossOriginIsolated })`.

Work on large files blocks the page while it runs; do it in a Web Worker if that matters.

Times in Node.js 24 for 16 million doubles (134 MB) on an AMD Ryzen 7 9800X3D, in milliseconds:

| | one thread: write | read | threads: write | read | MB |
|---|--:|--:|--:|--:|--:|
| not compressed | 71 | 36 | 73 | 59 | 134.2 |
| `.h5`, gzip and shuffle | 341 | 97 | 44 | 118 | 6.4 |
| `.pmat`, compressed | 126 | 67 | 30 | 60 | 5.2 |

## Limits

- One array or selection must fit in the memory of WebAssembly, which is at most 4 GB, and a dataset read at once in less than
  half of that. Read larger ones in parts.
- Everything in the [list of unsupported features](../../README.md#supported-features) applies here too.

## Tests

```shell
make test-wasm                                          # needs Node.js, and Python with numpy and h5py
node bindings/wasm/test/serve.js                        # then open the address that it prints
node bindings/wasm/test/serve.js 0 google-chrome        # the same page, without a window
```
