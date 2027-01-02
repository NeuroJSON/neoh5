# JData files (.pmat) through the HDF5 API

Status: **reading is implemented** (section 10 says how, and what is left out). Creating and changing
`.pmat` files is a plan: opening one for writing is an error.

A `.pmat` file is a BJData document, usually led by a JSON-Mmap table that gives the place of each
value. `H5Fopen`, `nh5_open` and the Python module open such a file as they open an HDF5 file, and the
same calls read it. They are to write and change it too.

Sources: the JData specification (*Metadata*, *Annotated array storage*, *Replacement records*,
*Data referencing and links*), the BJData specification and the JSON-Mmap specification 0.5
(github.com/NeuroJSON/jdata, bjdata and jsonmmap, read 2027-01-01), and the code of jdai 0.3.0.
Items marked *measured* were checked with a small program against jdai, at 284b4c6 and at 5a45237.

## 1. Which file is it

- Opening looks at the content, not the name: the HDF5 signature, else `[` or `{` of BJData.
- Creating looks at the name: `.pmat` (also `.jdb`, `.bmmap`) makes a JData file, every other name
  an HDF5 file. A file access property and a mode letter override the name.
- `H5Fis_hdf5` stays false for a JData file. `nh5_is_jdata` tells the two formats apart.
- JSON text is not read.

## 2. Objects

| HDF5 | JData |
|---|---|
| root group | the document's root object |
| group | object without a data annotation |
| path `/a/b` | `$.a.b` |
| dataset | typed N-D array, annotated array, number, string, or list of strings |
| attribute | member of the object's `_DataInfo_` |
| soft link `/a/b` | `{"_DataLink_": "$.a.b"}` |
| external link | `{"_DataLink_": "file.pmat:$.a.b"}` |
| second hard link | `{"_DataLink_": {"URI": "$.a.b", "LinkType": "hard"}}` |
| object reference | `{"_DataLink_": "$.a.b"}` as a value |

- **Hard links:** the value is stored under its first name, and the others are links with the
  `LinkType` `hard`. Without it a `_DataLink_` into the same file is a soft link.
- A document whose root is not an object is the only member, `data`, of the root group.
- HDF5 does not allow every name. In a name, `/` appears as `%2F`; an empty name appears as `%` and
  the name `.` as `%2E`. Of two members with one name, the last counts.
- Keywords are not shown as links: a group lists its members without `_DataInfo_`.
- A JData list that is not an array of numbers or strings is a group with the members `0`, `1`, ...;
  it can be read, and its members changed, but none added in the first version.
- Any other annotation (table, map, tree, graph, or a program's own single-key record) is a group
  too. What is not changed is copied byte for byte, so these survive editing.

## 3. Attributes: `_DataInfo_`

JData allows a `_DataInfo_` metadata node at every level, as the first child of what it describes.

- **No attributes:** the plain value and nothing else: `"x": 5`, `"x": "text"`, a bare typed array.
  A file whose objects have no attributes is ordinary JSON or BJData.
- **Group:** the first attribute adds `_DataInfo_`: `{"_DataInfo_": {"units": "mm"}, "x": ...}`
- **Dataset:** the first attribute turns the value into an annotated array that holds `_DataInfo_`:

      "x": {"_DataInfo_": {"units": "mm"}, "_ArrayType_": "double",
            "_ArraySize_": [2,3], "_ArrayData_": [...]}

  An array's payload stays a typed array. Deleting the last attribute gives the plain value back.
- **Number:** the same, with `_ArraySize_` the number `1`, not a list. This tells an HDF5 scalar
  from an array of one element (`[1]`). *Measured:* jsonlab and pyjdata read it as a number and jdai
  as an array of one; an empty `_ArraySize_` fails in jsonlab.
- **String:** `_ArrayType_` `"char"`, `_ArraySize_` `[1,n]`, and the UTF-8 bytes as `_ArrayData_`.
  *Measured:* jsonlab and jdai read it as text.
- **Enumeration:** `_DataInfo_` beside `_EnumKey_` and `_EnumValue_` (*measured:* read by jdai).
- **List of strings:** open; the character matrix would pad the strings.
- An attribute's value is any value of section 4, so it keeps its type and shape.
- `_DataReplaces_` is reserved by JData and never shown. The root's `_DataInfo_` also holds what the
  writing program recorded (format, version); these appear as attributes of `/`.

*Measured:* jdai, jsonlab and pyjdata read such arrays as arrays and drop the metadata, so the reader
here takes it from the undecoded annotation.

## 4. Types and values

| HDF5 | JData |
|---|---|
| integers 8 to 64 bits, half, single, double | the BJData type |
| complex | `_ArrayIsComplex_` |
| enumeration FALSE, TRUE | `logical` |
| other enumerations | `_EnumKey_`, `_EnumValue_` |
| strings | string, or list of strings |
| records | BJData structure-of-arrays |
| variable-length lists | list of typed arrays |
| virtual datasets, region references, bit fields, opaque types, other number layouts | error |

- Numbers are stored little-endian. A big-endian type is accepted and converted.
- **Enumerations:** the names, in the order of their codes, are `_EnumKey_`; the data are the 1-based
  positions. HDF5 codes other than 1, 2, 3, ... are kept as a list, `":enumCodes"`, in `_DataInfo_`.
- **Maximum dimensions** go in `_DataInfo_` as `":maxDims"`, the schema attribute of jsonlab's
  `jdict`, with infinity for an unlimited dimension. They are written only for datasets that can grow.
- Members of `_DataInfo_` that start with `:` are settings, not shown as attributes.

## 5. Dimensions and order

- A dataset's dimensions are `_ArraySize_`, in that order, whatever the order in memory. Element
  `(i, j)` in the file is element `(i, j)` for the caller.
- `_ArrayOrder_` decides how the payload is read: row-major (also when absent) as it lies;
  column-major transposed on the way in and out, tile by tile. BJData's column-major typed arrays
  (the dimension vector in an array of one) are treated alike.
- New arrays are row-major, as the caller's memory. A changed array keeps its order.
- A dataset access property gives the payload without transposing, with the dimensions reversed.

## 6. Storage

| HDF5 | JData |
|---|---|
| contiguous | typed array |
| chunks | N-D tiles, `_ArrayChunks_` |
| deflate, and shuffle | `_ArrayZipType_` `zlib`, `_ArrayShuffle_` |
| chunk index | `_ArrayChunkIndex_` |
| fill value | `":default"` in `_DataInfo_`, when it is not zero |
| chunk never written | `null` chunk; a constant chunk when the fill value is not zero |

`null` chunks match HDF5's late allocation: a large dataset can be created at once and filled in
any order.

`_ArrayFillValue_` is not used for HDF5's fill value: in JData it marks *missing* data, and jsonlab
turns every element equal to it into NaN. HDF5's is only what unwritten elements read as.

### Reading and writing part of an array

| Stored as | Read a slice | Write a slice |
|---|---|---|
| tiles | jdai: only the tiles it meets | jdai: in the tile's slot, else a replacement record |
| uncompressed | to add: copied from the mapped file | to add: written at its place |
| one compressed stream | the whole array is decoded, and kept while the file is open | the array is written again, in tiles if allowed |

Datasets made here with chunks get an index and slack (1/16 of each chunk, at least 64 bytes).

### Changing values

- **Fits:** written over the old value, the rest filled with no-ops (`N`).
- **Does not fit:** a replacement record after the document, and `{"_DataReplace_": "$k"}` in the
  old place. Record first, then stub, then table.
- **Repack:** `jdai::repack` puts moved values back; offered as a call and on closing a file whose
  moved share is large.

### Growing (`H5Dset_extent`)

*Measured:* `jdai::update` with a larger array works in place: it writes the whole array again as a
replacement record. Many small appends would therefore each cost the whole array. Proposed for
datasets with an unlimited slowest dimension, whose new tiles always come last in the list:

1. each chunk is a replacement record, and the list holds only stubs, with spare no-ops after them;
2. growing appends the new chunks' records, adds their stubs in the spare room, and rewrites
   `_ArraySize_`, `_ArrayZipSize_` and the index, which are written with fixed widths;
3. when the spare room is used up, the list of stubs, which is short, moves and its room doubles.

Growing another dimension changes the order of the tiles, so the list is written again. To settle:
a stub names its record by counting roots, so opening walks them all unless the table lists them;
and step 2 changes several places, so a crash between them needs an order of writes that is safe.

## 7. What jdai needs

*Measured*, in a file with a tiled array at `$.top` and the same one at `$.g.d`:

| Change | Result |
|---|---|
| `$.top`, same shape or larger | in place |
| `$.g.s`, a string of the same length | in place |
| `$.g.s` longer, `$.g.d` larger, or a new member | the whole file is written again |
| opening `$.g.d` for tiles | not found: the table lists only top-level members |

Groups are the normal case in HDF5, so these are added to jdai itself, for all its users:

1. table entries for datasets at any depth, and replacement records for them;
2. slices of uncompressed arrays;
3. growing, as above;
4. adding a member without writing the file again (room before the object's `}` and in the table);

A full rewrite goes into a new file that is then renamed (jdai since 9be4d9c), so a crash does not lose
the original.

Until 4 exists, new objects are kept in memory, compressed, and written at flush or close.

## 8. Order of work

1. Done: a layer between the API and the HDF5 object code; HDF5 files behave as before.
2. Done: reading groups, attributes, links, types, slices.
3. Creating files, and changing values.
4. Growing, adding members, repack.
5. Copying between the two formats.

Tests: `tests/test_jdata.py` writes files byte by byte from the specifications and reads them;
`tests/jdata_test.c` does so through the HDF5 API, and copies one into an HDF5 file that libhdf5 reads.
Damaged files must give errors. Once files are written, jdai and pyjdata must read them back.

## 9. To decide

How to store attributes of a list of strings.

## 10. How reading works

`src/jdata.cpp` walks the document and shows each value to the rest of the library as an object with
the messages (type, dimensions, layout, filters, attributes) an HDF5 object would have. Data stays in
the file until it is read. Uncompressed row-major arrays and tiles are read like HDF5's; column-major
ones are transposed piece by piece.

A build with `-DNEOH5_NO_JDATA` or `-DNEOH5_EXTERNAL_DEFLATE` leaves all of this out.

Left out, or different from what one may expect:

- **Codecs:** zlib, gzip, zstd and base64. An array compressed with lz4 or lzma gives an error when read.
- **Shown as groups**, with their parts as members: sparse arrays, `_ArrayShape_` forms, tables and
  every other annotation.
- **Not shown:** `_ArrayLabel_`, `_ArrayUnits_` and `_ArrayCoords_`.
- **Structures in `_DataInfo_`** are attributes that hold JSON text.
- **`H5Dread_chunk`** is an error: a stored chunk is not what HDF5's filters would have made.
- **Replacement records** are followed when the record names the place that refers to it; otherwise
  opening the file is an error.
