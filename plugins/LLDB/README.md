# LLDB

`lldb_abix.py` adds an `abix` command that answers from the ABIX metadata already embedded in the loaded image. It shells out to the `amc` binary, so the debugger never grows a second `.abix` parser.

```text
(lldb) command script import /path/to/plugins/LLDB/lldb_abix.py
(lldb) abix info
(lldb) abix type Foo
(lldb) abix function Foo::bar
(lldb) abix verify other.abix
```

`amc` is found on `PATH`, or through `AMC_BIN`.
