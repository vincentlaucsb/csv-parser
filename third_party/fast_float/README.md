# fast_float

The CMake build can reuse a compatible fast_float 9.x package. It checks a
parent-provided `FastFloat::fast_float` or `fast_float` target first. When neither
target exists, it searches for an installed package. It bundles v9.0.0 for
offline builds and for parent projects using an older version. The generated
standalone header uses classify_scalar's standard-library and fallback paths.
Configure with `CSV_USE_FAST_FLOAT=OFF` to select those paths in a CMake build.
Use that option when generating a custom compilation database for the
amalgamator so its compiler contexts match the standalone distribution.

The bundled source comes from [fast_float v9.0.0](https://github.com/fastfloat/fast_float/tree/7b546290044a3ad1f44ca7a36f42356048cc4f57).
The import changes the namespace, header guards, and fast_float macros to use
CSV-specific prefixes. The package's public include path stays reserved for
the parent application's headers.

To regenerate or verify the bundled files, give the script a local upstream
Git checkout that contains the pinned revision.

```sh
python tools/sync_fast_float.py path/to/fast_float
python tools/sync_fast_float.py path/to/fast_float --check
```
