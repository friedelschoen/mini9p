mini9p
======

A small 9p2000 server protocol implementation for C.

The library is allocation-free and transport-independent, making it particularly
suitable for embedded environments. All communication is callback-based which
makes it easy and cheap to implement and reuse behavior.

Build
-----

```
cmake -B build
cmake --build build
```

Documentation
-------------

API documentation and examples are generated as part of the build when Doxygen
is available.

License
-------

zlib. See LICENSE.
