# JData files (.pmat) through the HDF5 API

Status: **reading, creating and changing are implemented**. Section 7 says how files are written, and
section 8 what is left out.

A `.pmat` file is a BJData document, usually led by a JSON-Mmap table that gives the place of each
value. `H5Fopen`, `nh5_open` and the Python module open such a file as they open an HDF5 file, and the
same calls read, write and change it.

Sources: the JData specification (*Metadata*, *Annotated array storage*, *Replacement records*,
*Data referencing and links*), the BJData specification and the JSON-Mmap specification 0.5
(github.com/NeuroJSON/jdata, bjdata and jsonmmap, read 2027-01-01), and the code of jdai 0.3.0.
Items marked *measured* were checked with a small program against jdai, at 284b4c6 and at 5a45237.

## 1. Which file is it

- Opening looks at the content, not the name: the HDF5 signature, else `[` or `{` of BJData.
- Creating looks at the name: `.pmat` (also `.jdb`, `.bmmap`) makes a JData file, every other name
  an HDF5 file.
- `H5Fis_hdf5` is false for a JData file.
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

- **Hard links:** the value is stored under its first name, and the others are links with the
  `LinkType` `hard`. Without it a `_DataLink_` into the same file is a soft link.
- A document whose root is not an object is the only member, `data`, of the root group.
- HDF5 does not allow every name. In a name, `/` appears as `%2F`; an empty name appears as `%` and
  the name `.` as `%2E`. Of two members with one name, the last counts.
- Keywords are not shown as links: a group lists its members without `_DataInfo_`.
- A JData list that is not an array of numbers or strings is a group with the members `0`, `1`, ...;
  it can be read, and its members changed.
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
- **List of strings:** an enumeration, `_EnumKey_` with each different string once and `_EnumValue_` with
  their numbers, and the setting `":type": "string"` in `_DataInfo_`. A character matrix would pad the
  strings. *Measured:* jdai reads it as the list of strings. Lists of strings in several dimensions are
  stored so too, with or without attributes.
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
| records | BJData structure-of-arrays; with attributes, or a single one, a table with `_TableCols_` and `_TableRecords_` |
| variable-length lists | list of typed arrays |
| virtual datasets, references, bit fields, opaque and named types, other number layouts | error |

- Numbers are stored little-endian. A big-endian type is accepted and converted.
- **Enumerations:** the names, in the order of their codes, are `_EnumKey_`; the data are the 1-based
  positions. HDF5 codes other than 1, 2, 3, ... are kept as a list, `":enumCodes"`, in `_DataInfo_`.
- **Maximum dimensions** go in `_DataInfo_` as `":maxDims"`, the schema attribute of jsonlab's
  `jdict`, with infinity for an unlimited dimension. They are written only for datasets that can grow.
- **Complex numbers** have one form, whether the HDF5 type is a record with `r` and `i` or the complex
  type of HDF5 2.0. They read back as the first.
- **Members of records** that are enumerations keep their numbers, not the names.
- Members of `_DataInfo_` that start with `:` are settings, not shown as attributes:

  | Setting | Meaning |
  |---|---|
  | `:maxDims` | maximum dimensions |
  | `:default` | fill value; of complex numbers, a pair |
  | `:zipLevel` | compression level of the chunks; 0: they are stored as they are |
  | `:shape` | dimensions of an array of strings, or of a single record |
  | `:type` | `string`: the value is one string, or a list of strings |
  | `:enumCodes` | codes of an enumeration, when not 1, 2, 3, ... |

## 5. Dimensions and order

- A dataset's dimensions are `_ArraySize_`, in that order, whatever the order in memory. Element
  `(i, j)` in the file is element `(i, j)` for the caller.
- `_ArrayOrder_` decides how the payload is read: row-major (also when absent) as it lies;
  column-major transposed on the way in and out, tile by tile. BJData's column-major typed arrays
  (the dimension vector in an array of one) are treated alike.
- New arrays are row-major, as the caller's memory. A column-major array becomes row-major when its values
  are changed.

## 6. Storage

| HDF5 | JData |
|---|---|
| contiguous | typed array |
| chunks | N-D tiles, `_ArrayChunks_` |
| any compression | `_ArrayZipType_` `zstd`, `_ArrayShuffle_` |
| checksum | left out |
| chunk index | `_ArrayChunkIndex_` |
| fill value | `":default"` in `_DataInfo_`, when it is not zero |
| chunk never written | `null` chunk; a constant chunk when the fill value is not zero |

`null` chunks match HDF5's late allocation: a large dataset can be created at once and filled in
any order.

`_ArrayFillValue_` is not used for HDF5's fill value: in JData it marks *missing* data, and jsonlab
turns every element equal to it into NaN. HDF5's is only what unwritten elements read as.

**Compression.** A dataset created with deflate, or any other filter that compresses, gets Zstandard after a
byte shuffle: level 3 for deflate up to 6, level 6 for 7 and 8, level 9 for 9. Blocks end where the
byte planes of the shuffled chunk do. Files get smaller than with deflate, and are written many times
faster ([speed.md](speed.md)). A chunk that does not get smaller is stored as it is. Copying a dataset to
an HDF5 file turns this into shuffle and deflate, which every HDF5 library reads.

**Chunks at the edges** of an array are stored without the part outside it.

## 7. How files are written

`src/jdwrite.cpp` keeps a new file's groups, attributes and small values in memory, in the forms the rest of
the library uses, and writes the document when the file is flushed or closed.

- **Large arrays** (8 MB and more) go to their place in the file at once. Room for the text before them is
  left, and filled with no-ops.
- **More than 256 MB** in memory are written to the file, and the document refers to them there.
- **The table** (JSON-Mmap) lists the root's members, and the members of groups that are large.
- **Changing a file:** groups, values and attributes that were not touched are copied byte for byte, so
  annotations that have no HDF5 form survive. If the document still fits around the arrays in the file, it
  is written in place. Else a new file is made in the same folder, and takes the name when it is complete:
  a failure on the way leaves the old file.
- **Values that earlier programs moved** to replacement records after the document are put back in their place.
- A file that is opened for changing, and not changed, stays as it is.

Where files cannot be mapped to memory (Windows), a file that is changed is read completely.

Tests: `tests/test_jdata.py` writes files byte by byte from the specifications and reads them;
`tests/jdata_test.c` and `tests/jdtypes_test.c` write, change and copy files through the HDF5 API, and
libhdf5 reads the copies. `tests/test_jdwrite.py` makes the same random changes to a `.pmat` and an HDF5
file and compares them, and has jdai read the documents when it is installed. `make test-limits`
repeats this with limits so small that little arrays take the paths of large ones.

## 8. Limits

- **Not stored:** virtual datasets, object and region references (and with them dimension scales), bit fields,
  opaque data, named types, records with lists of their own length, and attributes of a dataset of such
  lists. Each is an error when it is created; nothing else is lost.
- **Lists of their own length** that all have the same length read back as a 2-D array.
- **Codecs:** zlib, gzip, zstd and base64 are read. An array compressed with lz4 or lzma gives an error.
- **Shown as groups**, with their parts as members: sparse arrays, `_ArrayShape_` forms, tables of other
  programs and every other annotation.
- **Not shown:** `_ArrayLabel_`, `_ArrayUnits_` and `_ArrayCoords_`.
- **Structures in `_DataInfo_`** are attributes that hold JSON text.
- **`H5Dread_chunk` and `H5Dwrite_chunk`** work on datasets without compression; the bytes of a compressed
  chunk are not what HDF5's filters would have made.
- **Replacement records** are followed when the record names the place that refers to it; otherwise
  opening the file is an error.
- JSON text is not read.

A build with `-DNEOH5_NO_JDATA` or `-DNEOH5_EXTERNAL_DEFLATE` leaves all of this out.
