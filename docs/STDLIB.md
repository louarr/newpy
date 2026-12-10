# NewPy Standard Library Reference (`std/`)

Auto-generated from `std/*.np` by `newpyc doc` (38 built-in modules).

## Modules

- [`std/cli`](#stdcli)
- [`std/collections`](#stdcollections)
- [`std/com`](#stdcom)
- [`std/csv`](#stdcsv)
- [`std/datetime`](#stddatetime)
- [`std/db`](#stddb)
- [`std/encoding`](#stdencoding)
- [`std/err`](#stderr)
- [`std/ffi`](#stdffi)
- [`std/fs`](#stdfs)
- [`std/gui`](#stdgui)
- [`std/http`](#stdhttp)
- [`std/image`](#stdimage)
- [`std/io`](#stdio)
- [`std/json`](#stdjson)
- [`std/log`](#stdlog)
- [`std/math`](#stdmath)
- [`std/mcp`](#stdmcp)
- [`std/ndarray`](#stdndarray)
- [`std/net`](#stdnet)
- [`std/os`](#stdos)
- [`std/path`](#stdpath)
- [`std/pdf`](#stdpdf)
- [`std/py`](#stdpy)
- [`std/random`](#stdrandom)
- [`std/re`](#stdre)
- [`std/scintilla`](#stdscintilla)
- [`std/soup`](#stdsoup)
- [`std/subprocess`](#stdsubprocess)
- [`std/sys`](#stdsys)
- [`std/thread`](#stdthread)
- [`std/time`](#stdtime)
- [`std/toml`](#stdtoml)
- [`std/tui`](#stdtui)
- [`std/ui`](#stdui)
- [`std/url`](#stdurl)
- [`std/webview`](#stdwebview)
- [`std/zip`](#stdzip)

## `std/cli`

```ruby
# NewPy Standard Library: cli (Command-Line Flag & Option Parser)

class CliResult
  flags: dict[str, bool]
  options: dict[str, str]
  positionals: list[str]
  sub_name: str
  sub_result: CliResult?
  def __init__(self, flags: dict[str, bool], options: dict[str, str], positionals: list[str], sub_name: str = "", sub_result: CliResult? = None)
  def has(self, name: str) -> bool
  def get(self, name: str, default_val: str = "") -> str
  def get_int(self, name: str, default_val: int = 0) -> int
  def try_get_int(self, name: str) -> Result[int, str]
  def try_get_float(self, name: str) -> Result[float, str]
  def get_float(self, name: str, default_val: float = 0.0) -> float
  def get_positional(self, idx: int, default_val: str = "") -> str
  def command(self) -> str
  def sub_args(self) -> list[str]

class CliParser
  flag_names: list[str]
  opt_names: list[str]
  opt_defaults: dict[str, str]
  short_map: dict[str, str]
  help_map: dict[str, str]
  sub_names: list[str]
  sub_parsers: dict[str, CliParser]
  sub_helps: dict[str, str]
  def __init__(self)
  def subcommand(self, name: str, sub: CliParser, help: str = "") -> void
  def flag(self, name: str, short: str = "", help: str = "") -> void
  def option(self, name: str, short: str = "", default_val: str = "", help: str = "") -> void
  def parse(self, argv: list[str]) -> CliResult
  def try_parse(self, argv: list[str]) -> Result[CliResult, str]
  def usage(self, prog: str = "app") -> str
```

## `std/collections`

```ruby
# NewPy Standard Library: collections (Deque, MinHeap, MaxHeap, PriorityQueue, LruCache, Counter, DefaultDict, OrderedSet, BitSet, Trie)

class Deque[T]
  def __init__(self, maxlen: int = 0)
  def push_back(self, val: T) -> void
  def push_front(self, val: T) -> void
  def pop_back(self) -> T
  def pop_front(self) -> T
  def try_pop_back(self) -> T?
  def try_pop_front(self) -> T?
  def peek_front(self) -> T
  def peek_back(self) -> T
  def try_peek_front(self) -> T?
  def try_peek_back(self) -> T?
  def __getitem__(self, idx: int) -> T
  def __setitem__(self, idx: int, val: T) -> void
  def len(self) -> int
  def is_empty(self) -> bool
  def max_len(self) -> int
  def clear(self) -> void
  def rotate(self, n: int = 1) -> void
  def extend(self, items: list[T]) -> void
  def extend_left(self, items: list[T]) -> void
  def to_list(self) -> list[T]
  def __str__(self) -> str

def deque[T](maxlen: int = 0) -> Deque[T]
def deque_from[T](items: list[T], maxlen: int = 0) -> Deque[T]

class MinHeap[T]
  def __init__(self)
  def push(self, val: T) -> void
  def pop(self) -> T
  def try_pop(self) -> T?
  def peek(self) -> T
  def try_peek(self) -> T?
  def push_pop(self, val: T) -> T
  def len(self) -> int
  def is_empty(self) -> bool
  def clear(self) -> void
  def to_sorted_list(self) -> list[T]

class MaxHeap[T]
  def __init__(self)
  def push(self, val: T) -> void
  def pop(self) -> T
  def try_pop(self) -> T?
  def peek(self) -> T
  def try_peek(self) -> T?
  def push_pop(self, val: T) -> T
  def len(self) -> int
  def is_empty(self) -> bool
  def clear(self) -> void
  def to_sorted_list(self) -> list[T]

def min_heap[T]() -> MinHeap[T]
def max_heap[T]() -> MaxHeap[T]

class PriorityQueue[T]
  def __init__(self, max_first: bool = False)
  def push(self, priority: int, item: T) -> void
  def pop(self) -> T
  def try_pop(self) -> T?
  def pop_with_priority(self) -> tuple[int, T]
  def peek(self) -> T
  def try_peek(self) -> T?
  def peek_priority(self) -> int
  def len(self) -> int
  def is_empty(self) -> bool
  def clear(self) -> void
  def to_sorted_list(self) -> list[T]

def priority_queue[T](max_first: bool = False) -> PriorityQueue[T]

class LruCache[K, V]
  def __init__(self, capacity: int)
  def get(self, key: K) -> V?
  def get_or(self, key: K, default: V) -> V
  def peek(self, key: K) -> V?
  def put(self, key: K, val: V) -> void
  def remove(self, key: K) -> bool
  def contains(self, key: K) -> bool
  def len(self) -> int
  def capacity(self) -> int
  def is_empty(self) -> bool
  def clear(self) -> void
  def keys(self) -> list[K]
  def values(self) -> list[V]
  def hits(self) -> int
  def misses(self) -> int
  def hit_rate(self) -> float
  def reset_stats(self) -> void

def lru_cache[K, V](capacity: int) -> LruCache[K, V]

class Counter[T]
  def __init__(self)
  def add(self, item: T, n: int = 1) -> void
  def sub(self, item: T, n: int = 1) -> void
  def update(self, items: list[T]) -> void
  def get(self, item: T) -> int
  def set(self, item: T, count: int) -> void
  def remove(self, item: T) -> int
  def contains(self, item: T) -> bool
  def total(self) -> int
  def len(self) -> int
  def is_empty(self) -> bool
  def clear(self) -> void
  def keys(self) -> list[T]
  def most_common(self, n: int = -1) -> list[tuple[T, int]]
  def least_common(self, n: int = -1) -> list[tuple[T, int]]
  def elements(self) -> list[T]
  def merge(self, other: Counter[T]) -> Counter[T]

def counter[T]() -> Counter[T]
def counter_from[T](items: list[T]) -> Counter[T]

class DefaultDict[K, V]
  def __init__(self, factory: () -> V)
  def get(self, key: K) -> V
  def peek(self, key: K) -> V?
  def set(self, key: K, val: V) -> void
  def contains(self, key: K) -> bool
  def remove(self, key: K) -> bool
  def pop(self, key: K) -> V?
  def len(self) -> int
  def is_empty(self) -> bool
  def clear(self) -> void
  def keys(self) -> list[K]
  def values(self) -> list[V]
  def __getitem__(self, key: K) -> V
  def __setitem__(self, key: K, val: V) -> void

def default_dict[K, V](factory: () -> V) -> DefaultDict[K, V]

class OrderedSet[T]
  def __init__(self)
  def add(self, item: T) -> bool
  def remove(self, item: T) -> bool
  def discard(self, item: T) -> void
  def contains(self, item: T) -> bool
  def len(self) -> int
  def is_empty(self) -> bool
  def clear(self) -> void
  def first(self) -> T?
  def last(self) -> T?
  def pop(self) -> T?
  def to_list(self) -> list[T]
  def union(self, other: OrderedSet[T]) -> OrderedSet[T]
  def intersection(self, other: OrderedSet[T]) -> OrderedSet[T]
  def difference(self, other: OrderedSet[T]) -> OrderedSet[T]

def ordered_set[T]() -> OrderedSet[T]
def ordered_set_from[T](items: list[T]) -> OrderedSet[T]

class BitSet
  def __init__(self)
  def set(self, bit: int) -> void
  def clear_bit(self, bit: int) -> void
  def toggle(self, bit: int) -> void
  def test(self, bit: int) -> bool
  def count(self) -> int
  def len(self) -> int
  def is_empty(self) -> bool
  def clear(self) -> void
  def to_list(self) -> list[int]
  def union(self, other: BitSet) -> BitSet
  def intersection(self, other: BitSet) -> BitSet
  def difference(self, other: BitSet) -> BitSet
  def equals(self, other: BitSet) -> bool

def bit_set() -> BitSet

class Trie
  def __init__(self)
  def insert(self, word: str, value: str = "") -> void
  def contains(self, word: str) -> bool
  def get(self, word: str) -> str?
  def starts_with(self, prefix: str) -> bool
  def remove(self, word: str) -> bool
  def keys_with_prefix(self, prefix: str, limit: int = -1) -> list[str]
  def len(self) -> int
  def is_empty(self) -> bool
  def clear(self) -> void

def trie() -> Trie
```

## `std/com`

```ruby
# NewPy Standard Library: com (Windows IDispatch COM Automation for Office & WMI)
# GC-finalized COM handles with `with` (__exit__) cleanup, VARIANT conversion,
# 2D SAFEARRAY bulk Excel range I/O, IEnumVARIANT iteration, and POSIX stubs.

enum ComVal
  Null
  Bool(bool)
  Int(int)
  Float(float)
  Str(str)
  Obj(ComObject)
def null_val() -> ComVal
def bool_val(v: bool) -> ComVal
def int_val(v: int) -> ComVal
def float_val(v: float) -> ComVal
def str_val(v: str) -> ComVal
def obj_val(v: ComObject) -> ComVal
def b(v: bool) -> ComVal
def i(v: int) -> ComVal
def f(v: float) -> ComVal
def s(v: str) -> ComVal
def o(v: ComObject) -> ComVal
def as_str(v: ComVal) -> str
def as_int(v: ComVal) -> int
def as_float(v: ComVal) -> float
def as_bool(v: ComVal) -> bool
def as_obj(v: ComVal) -> ComObject

impl ComVal
  def is_null(self) -> bool
  def as_str(self) -> str
  def as_int(self) -> int
  def as_float(self) -> float
  def as_bool(self) -> bool
  def as_obj(self) -> ComObject
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str

class ComObject
  handle: ptr
  def is_open(self) -> bool
  def get(self, member: str, args: list[ComVal] = []) -> ComVal
  def try_get(self, member: str, args: list[ComVal] = []) -> Result[ComVal, str]
  def get_str(self, member: str, args: list[ComVal] = []) -> str
  def get_int(self, member: str, args: list[ComVal] = []) -> int
  def get_float(self, member: str, args: list[ComVal] = []) -> float
  def get_bool(self, member: str, args: list[ComVal] = []) -> bool
  def get_obj(self, member: str, args: list[ComVal] = []) -> ComObject
  def get_path(self, dotted: str) -> ComVal
  def obj_path(self, dotted: str) -> ComObject
  def set(self, member: str, val: ComVal) -> void
  def set_str(self, member: str, val: str) -> void
  def set_int(self, member: str, val: int) -> void
  def set_float(self, member: str, val: float) -> void
  def set_bool(self, member: str, val: bool) -> void
  def set_obj(self, member: str, val: ComObject) -> void
  def call(self, member: str, args: list[ComVal] = []) -> ComVal
  def try_call(self, member: str, args: list[ComVal] = []) -> Result[ComVal, str]
  def call_obj(self, member: str, args: list[ComVal] = []) -> ComObject
  def get_grid(self, member: str = "Value", args: list[ComVal] = []) -> list[list[str]]
  def set_grid(self, rows: list[list[str]], member: str = "Value") -> void
  def items(self) -> list[ComVal]
  def close(self) -> void
  def __exit__(self) -> void
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
def is_available() -> bool
def create(progid: str) -> ComObject
def get_active(progid: str) -> ComObject
def get_object(moniker: str) -> ComObject
def try_create(progid: str) -> Result[ComObject, str]
def try_get_active(progid: str) -> Result[ComObject, str]
def try_get_object(moniker: str) -> Result[ComObject, str]
def wmi_query(wql: str, namespace_moniker: str = "winmgmts:") -> list[ComObject]
def wmi_rows(wql: str, props: list[str], namespace_moniker: str = "winmgmts:") -> list[dict[str, str]]
```

## `std/csv`

```ruby
# NewPy Standard Library: csv (RFC 4180 CSV parser & serializer)
def parse(text: str, delimiter: str = ",") -> list[list[str]]
def parse_dicts(text: str, delimiter: str = ",") -> list[dict[str, str]]
def stringify(rows: list[list[str]], delimiter: str = ",") -> str
def load(path: str, delimiter: str = ",") -> list[list[str]]
def dump(path: str, rows: list[list[str]], delimiter: str = ",") -> void
def try_parse(text: str, delimiter: str = ",") -> Result[list[list[str]], str]
def try_load(path: str, delimiter: str = ",") -> Result[list[list[str]], str]
def stringify_dicts(rows: list[dict[str, str]], headers: list[str], delimiter: str = ",") -> str
def dump_dicts(path: str, rows: list[dict[str, str]], headers: list[str], delimiter: str = ",") -> void
```

## `std/datetime`

```ruby
# NewPy Standard Library: datetime (UTC/local/offset dates, ms precision, ISO-8601/RFC3339/RFC2822, strptime, calendar math)

class DateTime
  year: int
  month: int
  day: int
  hour: int
  minute: int
  second: int
  weekday: int
  yearday: int
  is_utc: bool
  millisecond: int
  tz_offset_min: int
  def timestamp(self) -> int
  def timestamp_ms(self) -> int
  def timestamp_f(self) -> float
  def offset_minutes(self) -> int
  def offset_str(self) -> str
  def iso(self) -> str
  def iso_ms(self) -> str
  def rfc3339(self) -> str
  def rfc2822(self) -> str
  def format(self, fmt: str) -> str
  def add_ms(self, ms: int) -> DateTime
  def add_seconds(self, secs: int) -> DateTime
  def add_minutes(self, mins: int) -> DateTime
  def add_hours(self, hours: int) -> DateTime
  def add_days(self, days: int) -> DateTime
  def add_weeks(self, weeks: int) -> DateTime
  def add_months(self, months: int) -> DateTime
  def add_years(self, years: int) -> DateTime
  def diff_seconds(self, other: DateTime) -> int
  def diff_ms(self, other: DateTime) -> int
  def with_offset(self, offset_min: int) -> DateTime
  def start_of_day(self) -> DateTime
  def end_of_day(self) -> DateTime
  def replace(self, year: int = -1, month: int = -1, day: int = -1, hour: int = -1, minute: int = -1, second: int = -1, millisecond: int = -1) -> DateTime
  def iso_week(self) -> tuple[int, int]
  def date_str(self) -> str
  def time_str(self) -> str
  def weekday_name(self) -> str
  def month_name(self) -> str
  def is_weekend(self) -> bool
  def compare(self, other: DateTime) -> int
  def is_before(self, other: DateTime) -> bool
  def is_after(self, other: DateTime) -> bool
  def to_utc(self) -> DateTime
  def to_local(self) -> DateTime
  def __str__(self) -> str
  def __eq__(self, other: DateTime) -> bool
  def __lt__(self, other: DateTime) -> bool
  def __le__(self, other: DateTime) -> bool
  def __gt__(self, other: DateTime) -> bool
  def __ge__(self, other: DateTime) -> bool

def from_timestamp(ts: int, utc: bool = True) -> DateTime
def from_timestamp_ms(ts_ms: int, utc: bool = True, tz_offset_min: int = 0) -> DateTime
def from_timestamp_offset(ts: int, offset_min: int, millisecond: int = 0) -> DateTime
def utcnow() -> DateTime
def now() -> DateTime
def of(year: int, month: int, day: int, hour: int = 0, minute: int = 0, second: int = 0, utc: bool = True, millisecond: int = 0, tz_offset_min: int = 0) -> DateTime
def local_offset_seconds() -> int
def local_offset_minutes() -> int
def parse_iso(s: str) -> DateTime
def try_parse_iso(s: str) -> Result[DateTime, str]
def strptime(s: str, fmt: str) -> DateTime
def try_strptime(s: str, fmt: str) -> Result[DateTime, str]
def parse_rfc2822(s: str) -> DateTime
def try_parse_rfc2822(s: str) -> Result[DateTime, str]
def is_leap_year(year: int) -> bool
def days_in_month(year: int, month: int) -> int
def day_of_year(year: int, month: int, day: int) -> int
```

## `std/db`

```ruby
# NewPy Standard Library: db (Dynamic SQLite3 Database)

enum Value
  Null
  Int(int)
  Float(float)
  Str(str)
  Bytes(bytes)
def Null() -> Value
def Int(v: int) -> Value
def Float(v: float) -> Value
def Str(v: str) -> Value
def Bytes(v: bytes) -> Value
def Bool(v: bool) -> Value

class Row
  columns: list[str]
  values: list[Value]
  def len(self) -> int
  def has(self, col: str) -> bool
  def at(self, idx: int) -> Value
  def get(self, col: str) -> Value
  def is_null(self, col: str) -> bool
  def get_int(self, col: str, default: int = 0) -> int
  def get_float(self, col: str, default: float = 0.0) -> float
  def get_str(self, col: str, default: str = "") -> str
  def get_bytes(self, col: str, default: bytes = b"") -> bytes
  def get_bool(self, col: str, default: bool = False) -> bool
  def get_opt_int(self, col: str) -> int?
  def get_opt_float(self, col: str) -> float?
  def get_opt_str(self, col: str) -> str?
  def get_opt_bytes(self, col: str) -> bytes?
  def as_dict(self) -> dict[str, Value]
  def __str__(self) -> str

class Statement
  def is_open(self) -> bool
  def close(self) -> void
  def __exit__(self) -> void
  def reset(self) -> Statement
  def clear_bindings(self) -> Statement
  def param_count(self) -> int
  def bind_at(self, idx: int, val: Value) -> Statement
  def bind(self, params: list[Value]) -> Statement
  def bind_named(self, params: dict[str, Value]) -> Statement
  def next_row(self) -> Row?
  def execute(self) -> int
  def query(self) -> list[Row]
  def query_one(self) -> Row?

class Connection
  path: str
  def is_open(self) -> bool
  def close(self) -> void
  def __exit__(self) -> void
  def prepare(self, sql: str) -> Statement
  def exec_script(self, sql: str) -> void
  def execute(self, sql: str, params: list[Value]? = None) -> int
  def execute_named(self, sql: str, params: dict[str, Value]) -> int
  def execute_many(self, sql: str, param_rows: list[list[Value]]) -> int
  def query(self, sql: str, params: list[Value]? = None) -> list[Row]
  def query_named(self, sql: str, params: dict[str, Value]) -> list[Row]
  def try_execute(self, sql: str, params: list[Value]? = None) -> Result[int, str]
  def try_query(self, sql: str, params: list[Value]? = None) -> Result[list[Row], str]
  def query_one(self, sql: str, params: list[Value]? = None) -> Row?
  def query_one_named(self, sql: str, params: dict[str, Value]) -> Row?
  def try_query_one(self, sql: str, params: list[Value]? = None) -> Result[Row?, str]
  def begin(self) -> void
  def commit(self) -> void
  def rollback(self) -> void
  def in_transaction(self) -> bool
  def savepoint(self, name: str, body: () -> void) -> void
  def transaction(self, body: () -> void) -> void
  def try_transaction(self, body: () -> void) -> Result[bool, str]
  def last_insert_id(self) -> int
  def changes(self) -> int
  def total_changes(self) -> int
  def sqlite_version(self) -> str
  def set_busy_timeout(self, ms: int) -> void
  def pragma(self, name: str, value: str = "") -> list[Row]
  def enable_wal(self) -> str
  def enable_foreign_keys(self, enabled: bool = True) -> void
  def tables(self) -> list[str]
  def table_exists(self, name: str) -> bool
  def columns(self, table: str) -> list[str]
  def backup_to(self, dest_path: str) -> void
  def scalar_int(self, sql: str, params: list[Value]? = None, default_val: int = 0) -> int
  def scalar_float(self, sql: str, params: list[Value]? = None, default_val: float = 0.0) -> float
  def scalar_str(self, sql: str, params: list[Value]? = None, default_val: str = "") -> str
  def scalar_bool(self, sql: str, params: list[Value]? = None, default_val: bool = False) -> bool
  def scalar_bytes(self, sql: str, params: list[Value]? = None, default_val: bytes = b"") -> bytes
def open(path: str = ":memory:", lib_path: str = "") -> Connection
def open_readonly(path: str, lib_path: str = "") -> Connection
def open_uri(uri: str, readonly: bool = False, lib_path: str = "") -> Connection
def try_open(path: str = ":memory:", lib_path: str = "") -> Result[Connection, str]
def try_open_readonly(path: str, lib_path: str = "") -> Result[Connection, str]
```

## `std/encoding`

```ruby
# NewPy Standard Library: encoding (Base64/Base64URL/Base32, Hex, URL, HTML, SHA-256/512/1, MD5, CRC32, FNV-1a, HMAC, PBKDF2, HKDF, CSPRNG, UUIDv4)
def base64_encode(data: bytes) -> str
def base64_decode(s: str) -> bytes
def base64_encode_str(s: str) -> str
def base64_decode_str(s: str) -> str
def base64url_encode(data: bytes) -> str
def base64url_decode(s: str) -> bytes
def base64url_encode_str(s: str) -> str
def base64url_decode_str(s: str) -> str
def base32_encode(data: bytes) -> str
def base32_decode(s: str) -> bytes
def try_base32_decode(s: str) -> Result[bytes, str]
def random_bytes(n: int) -> bytes
def token_hex(nbytes: int = 32) -> str
def token_urlsafe(nbytes: int = 32) -> str
def uuid4() -> str
def sha256_hex(data: bytes) -> str
def sha256_bytes(data: bytes) -> bytes
def sha256_str(s: str) -> str
def sha256_file(file_path: str) -> str
def hmac_sha256_hex(key: bytes, msg: bytes) -> str
def hmac_sha256_bytes(key: bytes, msg: bytes) -> bytes
def hmac_sha256_str(key: str, msg: str) -> str
def sha512_hex(data: bytes) -> str
def sha512_bytes(data: bytes) -> bytes
def sha512_str(s: str) -> str
def sha512_file(file_path: str) -> str
def hmac_sha512_hex(key: bytes, msg: bytes) -> str
def hmac_sha512_bytes(key: bytes, msg: bytes) -> bytes
def hmac_sha512_str(key: str, msg: str) -> str
def sha1_hex(data: bytes) -> str
def sha1_bytes(data: bytes) -> bytes
def sha1_str(s: str) -> str
def md5_hex(data: bytes) -> str
def md5_bytes(data: bytes) -> bytes
def md5_str(s: str) -> str
def crc32(data: bytes) -> int
def crc32_str(s: str) -> int
def crc32_hex(data: bytes) -> str
def fnv1a_64(data: bytes) -> int
def fnv1a_64_str(s: str) -> int
def pbkdf2_hmac_sha256_hex(password: bytes, salt: bytes, iterations: int = 100000, dklen: int = 32) -> str
def pbkdf2_hmac_sha256(password: bytes, salt: bytes, iterations: int = 100000, dklen: int = 32) -> bytes
def pbkdf2_hmac_sha256_str(password: str, salt: str, iterations: int = 100000, dklen: int = 32) -> str
def hkdf_sha256_hex(ikm: bytes, salt: bytes, info: bytes, length: int = 32) -> str
def hkdf_sha256(ikm: bytes, salt: bytes, info: bytes, length: int = 32) -> bytes
def constant_time_eq_bytes(a: bytes, b: bytes) -> bool
def constant_time_eq(a: str, b: str) -> bool
def hex_encode(data: bytes) -> str
def hex_decode(s: str) -> bytes
def try_hex_decode(s: str) -> Result[bytes, str]
def try_base64_decode(s: str) -> Result[bytes, str]
def try_base64_decode_str(s: str) -> Result[str, str]
def try_base64url_decode(s: str) -> Result[bytes, str]
def try_base64url_decode_str(s: str) -> Result[str, str]
def url_encode(s: str, space_as_plus: bool = False) -> str
def url_decode(s: str, plus_as_space: bool = False) -> str
def try_url_decode(s: str, plus_as_space: bool = False) -> Result[str, str]
def html_escape(s: str) -> str
def html_unescape(s: str) -> str
```

## `std/err`

```ruby
# NewPy Standard Library: err (Structured Error parsing, chaining, accumulation & Result[T, E])
# ---------------------------------------------------------------------------
# Standard Error Kind Constants
# ---------------------------------------------------------------------------

enum Result[T, E]
  Ok(T)
  Err(E)

impl Result[T, E]
  def is_ok(self) -> bool
  def is_err(self) -> bool
  def is_ok_and(self, pred: (T) -> bool) -> bool
  def is_err_and(self, pred: (E) -> bool) -> bool
  def unwrap(self) -> T
  def unwrap_or(self, default_val: T) -> T
  def expect(self, msg: str) -> T
  def unwrap_err(self) -> E
  def expect_err(self, msg: str) -> E
  def map[U](self, f: (T) -> U) -> Result[U, E]
  def map_err[F](self, f: (E) -> F) -> Result[T, F]
  def map_or[U](self, default_val: U, f: (T) -> U) -> U
  def map_or_else[U](self, default_fn: (E) -> U, f: (T) -> U) -> U
  def and_then[U](self, f: (T) -> Result[U, E]) -> Result[U, E]
  def or_else[F](self, f: (E) -> Result[T, F]) -> Result[T, F]
  def and_val[U](self, other: Result[U, E]) -> Result[U, E]
  def or_val(self, other: Result[T, E]) -> Result[T, E]
  def filter_or(self, pred: (T) -> bool, err_val: E) -> Result[T, E]
  def filter_or_else(self, pred: (T) -> bool, err_fn: (T) -> E) -> Result[T, E]
  def ok(self) -> T?
  def err(self) -> E?
  def unwrap_or_else(self, f: (E) -> T) -> T
  def inspect(self, f: (T) -> void) -> Result[T, E]
  def inspect_err(self, f: (E) -> void) -> Result[T, E]
  def context(self, msg: str) -> Result[T, str]
  def with_context(self, f: () -> str) -> Result[T, str]
  def to_error(self) -> Result[T, Error]

class Error
  kind: str
  message: str
  cause: Error? = None
  def __str__(self) -> str
  def __eq__(self, other: Error) -> bool
  def is_kind(self, expected: str) -> bool
  def has_cause(self) -> bool
  def depth(self) -> int
  def root_cause(self) -> Error
  def chain(self) -> list[Error]
  def has_kind(self, expected: str) -> bool
  def wrap(self, kind: str, message: str) -> Error
  def with_context(self, ctx: str) -> Error
  def full_message(self) -> str
  def format_chain(self) -> str
  def raise_it(self) -> void
def parse(raw: str) -> Error
def parse_chain(raw: str) -> Error
def is_kind(raw: str, expected: str) -> bool
def kind_of(raw: str) -> str
def message_of(raw: str) -> str
def format(kind: str, message: str) -> str
def wrap_msg(context: str, cause: str) -> str
def raise_kind(kind: str, message: str) -> void
def ensure(cond: bool, kind: str, message: str) -> void
def ok[T, E](val: T) -> Result[T, E]
def fail[T, E](err_val: E) -> Result[T, E]
def ok_str[T](val: T) -> Result[T, str]
def err_str[T](msg: str) -> Result[T, str]
def from_opt[T, E](opt: T?, err_val: E) -> Result[T, E]
def from_opt_else[T, E](opt: T?, err_fn: () -> E) -> Result[T, E]
def try_call[T](f: () -> T) -> Result[T, str]
def try_call_err[T](f: () -> T) -> Result[T, Error]
def collect[T, E](results: list[Result[T, E]]) -> Result[list[T], E]
def partition[T, E](results: list[Result[T, E]]) -> tuple[list[T], list[E]]
def ok_values[T, E](results: list[Result[T, E]]) -> list[T]
def err_values[T, E](results: list[Result[T, E]]) -> list[E]

class ErrorList
  errors: list[Error]
  def add(self, e: Error) -> void
  def add_msg(self, kind: str, message: str) -> void
  def add_raw(self, raw: str) -> void
  def extend(self, other: ErrorList) -> void
  def len(self) -> int
  def is_empty(self) -> bool
  def has_errors(self) -> bool
  def first(self) -> Error?
  def has_kind(self, expected: str) -> bool
  def messages(self) -> list[str]
  def __str__(self) -> str
  def to_error(self, kind: str = "MultiError") -> Error
  def raise_if_any(self, kind: str = "MultiError") -> void
  def to_result[T](self, val: T) -> Result[T, str]
def error_list() -> ErrorList
```

## `std/ffi`

```ruby
# NewPy Standard Library: ffi (Raw pointers, typed buffers, C strings, and dynamic libs)
def alloc(nbytes: int) -> ptr
def realloc(p: ptr, nbytes: int) -> ptr
def free(p: ptr) -> void
def aligned_alloc(align: int, nbytes: int) -> ptr
def aligned_free(p: ptr) -> void
def aligned_free_fn_ptr() -> ptr
def is_null(p: ptr) -> bool
def ptr_add(p: ptr, offset: int) -> ptr
def ptr_diff(a: ptr, b: ptr) -> int
def ptr_to_int(p: ptr) -> int
def int_to_ptr(addr: int) -> ptr
def copy(dst: ptr, src: ptr, nbytes: int) -> void
def zero(dst: ptr, nbytes: int) -> void
def secure_zero(dst: ptr, nbytes: int) -> void
def fill(dst: ptr, byte_val: int, nbytes: int) -> void
def memcmp(a: ptr, b: ptr, nbytes: int) -> int
def memeq(a: ptr, b: ptr, nbytes: int) -> bool
def read_i8(p: ptr, offset: int = 0) -> int
def read_u8(p: ptr, offset: int = 0) -> int
def read_i16(p: ptr, offset: int = 0) -> int
def read_u16(p: ptr, offset: int = 0) -> int
def read_i32(p: ptr, offset: int = 0) -> int
def read_u32(p: ptr, offset: int = 0) -> int
def read_i64(p: ptr, offset: int = 0) -> int
def read_u64(p: ptr, offset: int = 0) -> int
def read_f32(p: ptr, offset: int = 0) -> float
def read_f64(p: ptr, offset: int = 0) -> float
def read_ptr(p: ptr, offset: int = 0) -> ptr
def write_i8(p: ptr, val: int, offset: int = 0) -> void
def write_u8(p: ptr, val: int, offset: int = 0) -> void
def write_i16(p: ptr, val: int, offset: int = 0) -> void
def write_u16(p: ptr, val: int, offset: int = 0) -> void
def write_i32(p: ptr, val: int, offset: int = 0) -> void
def write_u32(p: ptr, val: int, offset: int = 0) -> void
def write_i64(p: ptr, val: int, offset: int = 0) -> void
def write_u64(p: ptr, val: int, offset: int = 0) -> void
def write_f32(p: ptr, val: float, offset: int = 0) -> void
def write_f64(p: ptr, val: float, offset: int = 0) -> void
def write_ptr(p: ptr, val: ptr, offset: int = 0) -> void
def read_i16_le(p: ptr, offset: int = 0) -> int
def read_u16_le(p: ptr, offset: int = 0) -> int
def read_i16_be(p: ptr, offset: int = 0) -> int
def read_u16_be(p: ptr, offset: int = 0) -> int
def read_i32_le(p: ptr, offset: int = 0) -> int
def read_u32_le(p: ptr, offset: int = 0) -> int
def read_i32_be(p: ptr, offset: int = 0) -> int
def read_u32_be(p: ptr, offset: int = 0) -> int
def read_i64_le(p: ptr, offset: int = 0) -> int
def read_u64_le(p: ptr, offset: int = 0) -> int
def read_i64_be(p: ptr, offset: int = 0) -> int
def read_u64_be(p: ptr, offset: int = 0) -> int
def read_f32_le(p: ptr, offset: int = 0) -> float
def read_f32_be(p: ptr, offset: int = 0) -> float
def read_f64_le(p: ptr, offset: int = 0) -> float
def read_f64_be(p: ptr, offset: int = 0) -> float
def write_i16_le(p: ptr, val: int, offset: int = 0) -> void
def write_u16_le(p: ptr, val: int, offset: int = 0) -> void
def write_i16_be(p: ptr, val: int, offset: int = 0) -> void
def write_u16_be(p: ptr, val: int, offset: int = 0) -> void
def write_i32_le(p: ptr, val: int, offset: int = 0) -> void
def write_u32_le(p: ptr, val: int, offset: int = 0) -> void
def write_i32_be(p: ptr, val: int, offset: int = 0) -> void
def write_u32_be(p: ptr, val: int, offset: int = 0) -> void
def write_i64_le(p: ptr, val: int, offset: int = 0) -> void
def write_u64_le(p: ptr, val: int, offset: int = 0) -> void
def write_i64_be(p: ptr, val: int, offset: int = 0) -> void
def write_u64_be(p: ptr, val: int, offset: int = 0) -> void
def write_f32_le(p: ptr, val: float, offset: int = 0) -> void
def write_f32_be(p: ptr, val: float, offset: int = 0) -> void
def write_f64_le(p: ptr, val: float, offset: int = 0) -> void
def write_f64_be(p: ptr, val: float, offset: int = 0) -> void
def read_cstr(p: ptr, max_len: int = -1) -> str
def write_cstr(p: ptr, s: str, cap: int) -> void
def cstr_ptr(s: str) -> ptr
def read_wstr(p: ptr, max_units: int = -1) -> str
def write_wstr(p: ptr, s: str, cap_units: int) -> int
def read_cstr_array(p: ptr, count: int = -1) -> list[str]
def read_ptr_array(p: ptr, count: int) -> list[ptr]
def read_i32_array(p: ptr, count: int) -> list[int]
def read_u32_array(p: ptr, count: int) -> list[int]
def read_i64_array(p: ptr, count: int) -> list[int]
def read_f32_array(p: ptr, count: int) -> list[float]
def read_f64_array(p: ptr, count: int) -> list[float]
def read_bytes(p: ptr, nbytes: int) -> bytes
def write_bytes(p: ptr, data: bytes) -> void
def last_errno() -> int
def set_errno(val: int) -> void
def last_os_error() -> int
def format_os_error(code: int) -> str
def dlerror() -> str
def ptr_size() -> int
def page_size() -> int
def c_long_size() -> int
def wchar_size() -> int
def is_little_endian() -> bool
def lib_name(base: str) -> str
def call_i64(fn_p: ptr, args: list[int] = []) -> int
def call_ptr(fn_p: ptr, args: list[int] = []) -> ptr
def call_void(fn_p: ptr, args: list[int] = []) -> void
def call_f64_1(fn_p: ptr, a0: float) -> float
def call_f64_2(fn_p: ptr, a0: float, a1: float) -> float
def call_i32(fn_p: ptr, args: list[int] = []) -> int
def call_u32(fn_p: ptr, args: list[int] = []) -> int

class Fn
  handle: ptr
  name: str
  def __init__(self, handle: ptr, name: str = "<fn>")
  def ptr(self) -> ptr
  def call_i32(self, args: list[int] = []) -> int
  def call_u32(self, args: list[int] = []) -> int
  def call_i64(self, args: list[int] = []) -> int
  def call_ptr(self, args: list[int] = []) -> ptr
  def call_void(self, args: list[int] = []) -> void
  def call_f64_1(self, a0: float) -> float
  def call_f64_2(self, a0: float, a1: float) -> float
  def __str__(self) -> str

def func(fn_p: ptr, name: str = "<fn>") -> Fn
def dlopen(path: str) -> ptr
def dlsym(lib: ptr, name: str) -> ptr
def dlclose(lib: ptr) -> void
def try_dlopen(path: str) -> Result[ptr, str]
def try_dlsym(lib: ptr, name: str) -> Result[ptr, str]

class Library
  handle: ptr
  path: str
  def __init__(self, path: str)
  def is_open(self) -> bool
  def sym(self, name: str) -> ptr
  def try_sym(self, name: str) -> Result[ptr, str]
  def has_sym(self, name: str) -> bool
  def func(self, name: str) -> Fn
  def try_func(self, name: str) -> Result[Fn, str]
  def close(self) -> void
  def __exit__(self) -> void
  def __str__(self) -> str

def open_library(path: str) -> Library
def try_open_library(path: str) -> Result[Library, str]
def open_self() -> Library
def try_open_self() -> Result[Library, str]
def open_any(candidates: list[str]) -> Library
def try_open_any(candidates: list[str]) -> Result[Library, str]

class Buffer
  def __init__(self, size: int)
  def ptr(self, offset: int = 0) -> ptr
  def len(self) -> int
  def bytes(self) -> bytes
  def as_bytes(self) -> bytes
  def to_bytes(self) -> bytes
  def __getitem__(self, idx: int) -> int
  def __setitem__(self, idx: int, val: int) -> void
  def zero(self) -> void
  def secure_zero(self) -> void
  def fill(self, byte_val: int, offset: int = 0, length: int = -1) -> void
  def slice(self, offset: int, length: int) -> bytes
  def read_bytes(self, offset: int, length: int) -> bytes
  def copy_from(self, data: bytes, offset: int = 0) -> void
  def write_bytes(self, data: bytes, offset: int = 0) -> void
  def resize(self, new_size: int) -> void
  def equals(self, other: Buffer) -> bool
  def read_i8(self, offset: int = 0) -> int
  def read_u8(self, offset: int = 0) -> int
  def read_i16(self, offset: int = 0) -> int
  def read_u16(self, offset: int = 0) -> int
  def read_i32(self, offset: int = 0) -> int
  def read_u32(self, offset: int = 0) -> int
  def read_i64(self, offset: int = 0) -> int
  def read_u64(self, offset: int = 0) -> int
  def read_f32(self, offset: int = 0) -> float
  def read_f64(self, offset: int = 0) -> float
  def read_ptr(self, offset: int = 0) -> ptr
  def write_i8(self, val: int, offset: int = 0) -> void
  def write_u8(self, val: int, offset: int = 0) -> void
  def write_i16(self, val: int, offset: int = 0) -> void
  def write_u16(self, val: int, offset: int = 0) -> void
  def write_i32(self, val: int, offset: int = 0) -> void
  def write_u32(self, val: int, offset: int = 0) -> void
  def write_i64(self, val: int, offset: int = 0) -> void
  def write_u64(self, val: int, offset: int = 0) -> void
  def write_f32(self, val: float, offset: int = 0) -> void
  def write_f64(self, val: float, offset: int = 0) -> void
  def write_ptr(self, val: ptr, offset: int = 0) -> void
  def read_i16_le(self, offset: int = 0) -> int
  def read_u16_le(self, offset: int = 0) -> int
  def read_i16_be(self, offset: int = 0) -> int
  def read_u16_be(self, offset: int = 0) -> int
  def read_i32_le(self, offset: int = 0) -> int
  def read_u32_le(self, offset: int = 0) -> int
  def read_i32_be(self, offset: int = 0) -> int
  def read_u32_be(self, offset: int = 0) -> int
  def read_i64_le(self, offset: int = 0) -> int
  def read_u64_le(self, offset: int = 0) -> int
  def read_i64_be(self, offset: int = 0) -> int
  def read_u64_be(self, offset: int = 0) -> int
  def read_f32_le(self, offset: int = 0) -> float
  def read_f32_be(self, offset: int = 0) -> float
  def read_f64_le(self, offset: int = 0) -> float
  def read_f64_be(self, offset: int = 0) -> float
  def write_i16_le(self, val: int, offset: int = 0) -> void
  def write_u16_le(self, val: int, offset: int = 0) -> void
  def write_i16_be(self, val: int, offset: int = 0) -> void
  def write_u16_be(self, val: int, offset: int = 0) -> void
  def write_i32_le(self, val: int, offset: int = 0) -> void
  def write_u32_le(self, val: int, offset: int = 0) -> void
  def write_i32_be(self, val: int, offset: int = 0) -> void
  def write_u32_be(self, val: int, offset: int = 0) -> void
  def write_i64_le(self, val: int, offset: int = 0) -> void
  def write_u64_le(self, val: int, offset: int = 0) -> void
  def write_i64_be(self, val: int, offset: int = 0) -> void
  def write_u64_be(self, val: int, offset: int = 0) -> void
  def write_f32_le(self, val: float, offset: int = 0) -> void
  def write_f32_be(self, val: float, offset: int = 0) -> void
  def write_f64_le(self, val: float, offset: int = 0) -> void
  def write_f64_be(self, val: float, offset: int = 0) -> void
  def read_cstr(self, offset: int = 0) -> str
  def write_cstr(self, text: str, offset: int = 0) -> void
  def read_wstr(self, offset: int = 0) -> str
  def write_wstr(self, text: str, offset: int = 0) -> int
  def view(self, offset: int = 0, length: int = -1) -> View
  def cursor(self) -> Cursor
  def __str__(self) -> str

class View
  def __init__(self, base: ptr, size: int)
  def ptr(self, offset: int = 0) -> ptr
  def len(self) -> int
  def is_empty(self) -> bool
  def subview(self, offset: int, length: int) -> View
  def to_bytes(self) -> bytes
  def read_bytes(self, offset: int, length: int) -> bytes
  def write_bytes(self, data: bytes, offset: int = 0) -> void
  def zero(self) -> void
  def secure_zero(self) -> void
  def fill(self, byte_val: int, offset: int = 0, length: int = -1) -> void
  def equals(self, other: View) -> bool
  def __getitem__(self, idx: int) -> int
  def __setitem__(self, idx: int, val: int) -> void
  def read_i8(self, offset: int = 0) -> int  # ..read_ptr, read_*_le/be, write_*, write_*_le/be
  def read_cstr(self, offset: int = 0) -> str
  def write_cstr(self, text: str, offset: int = 0) -> void
  def read_wstr(self, offset: int = 0) -> str
  def write_wstr(self, text: str, offset: int = 0) -> int
  def cursor(self) -> Cursor
  def __str__(self) -> str

def view(base: ptr, size: int) -> View

class Cursor
  def __init__(self, v: View)
  def pos(self) -> int
  def len(self) -> int
  def remaining(self) -> int
  def is_eof(self) -> bool
  def rewind(self) -> void
  def seek(self, pos: int) -> void
  def skip(self, n: int) -> void
  def align(self, alignment: int) -> int
  def read_i8(self) -> int  # ..read_ptr, read_*_le/be, write_*, write_*_le/be
  def read_bytes(self, length: int) -> bytes
  def read_cstr(self) -> str
  def read_wstr(self) -> str
  def write_bytes(self, data: bytes) -> void
  def write_cstr(self, text: str) -> int
  def write_wstr(self, text: str) -> int
  def __str__(self) -> str

def cursor(buf: Buffer) -> Cursor

def buffer(size: int) -> Buffer
def from_bytes(data: bytes) -> Buffer
def cstr_buf(s: str) -> Buffer
def wstr_buf(s: str) -> Buffer
def out_ptr() -> Buffer
def out_i32() -> Buffer
def out_u32() -> Buffer
def out_i64() -> Buffer
def out_u64() -> Buffer
def out_f32() -> Buffer
def out_f64() -> Buffer
def out_bool() -> Buffer

class Handle
  label: str
  def __init__(self, raw: ptr, dtor: ptr = null_ptr(), label: str = "Handle")
  def is_open(self) -> bool
  def ptr(self) -> ptr
  def try_ptr(self) -> Result[ptr, str]
  def raw(self) -> ptr
  def close(self) -> void
  def release(self) -> ptr
  def view(self, size: int) -> View
  def __exit__(self) -> void
  def __str__(self) -> str

def free_fn_ptr() -> ptr
def handle(raw: ptr, dtor: ptr = null_ptr(), label: str = "Handle") -> Handle
def managed_alloc(nbytes: int, label: str = "Alloc") -> Handle
def managed_aligned_alloc(align: int, nbytes: int, label: str = "AlignedAlloc") -> Handle

class Arena
  def __init__(self)
  def is_open(self) -> bool
  def count(self) -> int
  def alloc(self, nbytes: int) -> ptr
  def aligned_alloc(self, align: int, nbytes: int) -> ptr
  def track(self, raw: ptr, dtor: ptr = null_ptr()) -> ptr
  def cstr(self, s: str) -> ptr
  def wstr(self, s: str) -> ptr
  def bytes_copy(self, data: bytes) -> ptr
  def cstr_array(self, items: list[str]) -> ptr
  def wstr_array(self, items: list[str]) -> ptr
  def i32_array(self, items: list[int]) -> ptr
  def u32_array(self, items: list[int]) -> ptr
  def i64_array(self, items: list[int]) -> ptr
  def f32_array(self, items: list[float]) -> ptr
  def f64_array(self, items: list[float]) -> ptr
  def ptr_array(self, items: list[ptr], null_terminated: bool = False) -> ptr
  def view(self, raw: ptr, size: int) -> View
  def reset(self) -> void
  def close(self) -> void
  def __exit__(self) -> void
  def __str__(self) -> str

def arena() -> Arena
```

## `std/fs`

```ruby
def read_text(path: str) -> str
def read_file(path: str) -> str
def read_lines(path: str) -> list[str]
def write_text(path: str, content: str) -> void
def write_file(path: str, content: str) -> void
def append_text(path: str, content: str) -> void
def exists(path: str) -> bool
def file_exists(path: str) -> bool
def is_file(path: str) -> bool
def is_dir(path: str) -> bool
def is_symlink(path: str) -> bool
def file_size(path: str) -> int
def mkdir(path: str) -> bool
def mkdir_all(path: str) -> bool
def remove(path: str) -> bool
def rmdir(path: str) -> bool
def rename(src: str, dst: str) -> bool
def copy_file(src: str, dst: str) -> bool
def copy_dir(src: str, dst: str) -> bool
def move(src: str, dst: str) -> bool
def listdir(path: str) -> list[str]
def read_dir(path: str = ".") -> list[DirEntry]
def read_bytes(path: str) -> bytes
def read_bytes_range(path: str, offset: int, length: int) -> bytes
def write_bytes(path: str, data: bytes) -> void
def append_bytes(path: str, data: bytes) -> void
def write_lines(path: str, lines: list[str]) -> void
def write_text_atomic(path: str, content: str) -> void
def write_bytes_atomic(path: str, data: bytes) -> void
def touch(path: str) -> void
def walk(root: str) -> list[str]
def walk_files(root: str) -> list[str]
def remove_all(target: str) -> bool
def is_empty_dir(path: str) -> bool
def dir_size(path: str) -> int
def ensure_parent_dir(path: str) -> bool
def temp_dir() -> str
def temp_file(prefix: str = "newpy_") -> str
def create_temp_file(prefix: str = "np_", suffix: str = ".tmp") -> str
def create_temp_dir(prefix: str = "np_dir_") -> str
# RAII: TempDir(prefix = "np_dir_"), TempFile(prefix = "np_", suffix = ".tmp") (.path(), .keep(), .cleanup(), with ... as)
def glob(root: str, pattern: str) -> list[str]  # supports *, ?, **, [abc]/[a-z]/[!a-z]
def must_mkdir(path: str) -> void
def must_mkdir_all(path: str) -> void
def must_remove(path: str) -> void
def must_remove_all(path: str) -> void
def must_rename(src: str, dst: str) -> void
def must_move(src: str, dst: str) -> void
def must_copy_file(src: str, dst: str) -> void
def stat(path: str) -> Stat
def lstat(path: str) -> Stat
def try_stat(path: str) -> Result[Stat, str]
def mtime_ms(path: str) -> int
def set_times(path: str, atime_ms: int, mtime_ms: int) -> bool
def set_readonly(path: str, ro: bool) -> bool
def chmod(path: str, mode: int) -> bool
def same_file(a: str, b: str) -> bool
def hard_link(src: str, dst: str) -> bool
def symlink(target: str, link_path: str) -> bool
def read_link(path: str) -> str
def realpath(path: str) -> str
def disk_usage(path: str = ".") -> DiskUsage  # .total, .free, .used
def open(path: str, mode: str = "r") -> File
def try_open(path: str, mode: str = "r") -> Result[File, str]
# File methods: is_open, read, read_line, read_lines, read_bytes, read_all_bytes, write, write_line, write_bytes, seek, tell, size, truncate, flush, sync, lock, try_lock, unlock, close
# Result wrappers: try_read_text, try_write_text, try_read_bytes, try_write_bytes, try_read_lines, try_listdir, try_remove, try_mkdir_all, try_copy_file, try_move
def must_mkdir(path: str) -> void
def must_remove(path: str) -> void
def must_rename(src: str, dst: str) -> void
def must_copy_file(src: str, dst: str) -> void

class File
  def __init__(self, handle: ptr)
  def read_line(self) -> str?
  def write(self, text: str) -> void
  def flush(self) -> void
  def close(self) -> void
  def __exit__(self) -> void
def open(path: str, mode: str = "r") -> File
def try_read_text(p: str) -> Result[str, str]
def try_write_text(p: str, content: str) -> Result[bool, str]
def try_read_bytes(p: str) -> Result[bytes, str]
def try_write_bytes(p: str, data: bytes) -> Result[bool, str]
```

## `std/gui`

```ruby
# NewPy Standard Library: gui (Pure Native Win32 GUI — zero WebView2 dependency)
def load_icon(path: str, size: int = 16) -> ptr
def load_bitmap(path: str) -> ptr
def stock_icon(name: str) -> ptr
def action_bitmap(name: str) -> ptr

class ImageList
  handle: ptr
  def __init__(self, size: int = 16)
  def add_icon(self, icon: ptr) -> int
  def add_bitmap(self, bmp: ptr) -> int

class Toolbar
  win_handle: ptr
  handle: ptr
  def set_image_list(self, il: ImageList) -> void
  def add_button(self, text: str, icon_idx: int = -1, on_click: ptr = fn_ptr(_noop_click)) -> void
  def add_button_fn(self, text: str, icon_idx: int, on_click: () -> void) -> void
  def add_separator(self) -> void

class StatusBar
  handle: ptr
  def set_text(self, text: str, part: int = 0) -> void
  def set_parts(self, p0: int, p1: int, p2: int) -> void
def set_clipboard(text: str) -> void
def get_clipboard() -> str
def prompt_text(owner: Window, title: str, message: str, default: str = "") -> str?
def prompt_choice(owner: Window, title: str, message: str, options: list[str]) -> str?
def is_system_dark_mode() -> bool
def set_font(ctrl_hwnd: ptr, family: str, pt_size: int = 10, bold: bool = False, italic: bool = False) -> void
def alert(title: str, message: str) -> void
def clipboard_set(text: str) -> void
def clipboard_get() -> str
def color_dialog(initial_rgb: int = 0) -> int?
def confirm(title: str, message: str) -> bool
def yes_no_cancel(title: str, message: str) -> int
def open_file_dialog(title: str = "Open File", filter: str = "All Files (*.*)|*.*") -> str?
def save_file_dialog(title: str = "Save File", filter: str = "All Files (*.*)|*.*") -> str?
def open_folder_dialog(title: str = "Select Folder") -> str?

class Button
  handle: ptr
  def hwnd(self) -> ptr
  def set_text(self, text: str) -> void
  def text(self) -> str
  def set_enabled(self, enabled: bool) -> void
  def set_visible(self, visible: bool) -> void
  def set_bounds(self, x: int, y: int, w: int, h: int) -> void
  def focus(self) -> void

class Label
  handle: ptr
  def hwnd(self) -> ptr
  def set_text(self, text: str) -> void
  def text(self) -> str
  def set_enabled(self, enabled: bool) -> void
  def set_visible(self, visible: bool) -> void
  def set_bounds(self, x: int, y: int, w: int, h: int) -> void

class Input
  handle: ptr
  def hwnd(self) -> ptr
  def value(self) -> str
  def set_value(self, text: str) -> void
  def set_placeholder(self, text: str) -> void
  def on_submit(self, cb: ptr) -> void
  def on_submit_fn(self, cb: () -> void) -> void
  def on_key(self, cb: ptr) -> void
  def move_caret_end(self) -> void
  def select_all(self) -> void
  def set_enabled(self, enabled: bool) -> void
  def set_visible(self, visible: bool) -> void
  def set_bounds(self, x: int, y: int, w: int, h: int) -> void
  def focus(self) -> void
  def set_mono_font(self, pt_size: int = 10) -> void
  def scroll_to_end(self) -> void

class Checkbox
  handle: ptr
  def is_checked(self) -> bool
  def set_checked(self, checked: bool) -> void

class Progress
  handle: ptr
  def set_value(self, pct: int) -> void

class Slider
  handle: ptr
  def value(self) -> int

class Table
  win_handle: ptr
  handle: ptr
  def add_row(self, cells: list[str]) -> void
  def clear(self) -> void
  def selected_row(self) -> int
  def set_col_width(self, col: int, width: int) -> void
  def add_context_item(self, label: str, cb: ptr) -> void
  def add_context_separator(self) -> void
  def on_select(self, cb: ptr) -> void

class TreeView
  win_handle: ptr
  handle: ptr
  def set_image_list(self, il: ImageList) -> void
  def add_root(self, text: str, icon_idx: int = -1) -> ptr
  def add_child(self, parent: ptr, text: str, icon_idx: int = -1) -> ptr
  def expand(self, item: ptr) -> void
  def clear(self) -> void
  def on_select(self, cb: ptr) -> void
  def add_context_item(self, label: str, cb: ptr) -> void
  def add_context_separator(self) -> void

class Menu
  win_handle: ptr
  handle: ptr
  def item(self, label: str, on_click: ptr = fn_ptr(_noop_click)) -> void
  def item_icon(self, label: str, icon: str, on_click: ptr = fn_ptr(_noop_click)) -> void
  def item_fn(self, label: str, on_click: () -> void) -> void
  def separator(self) -> void
  def submenu(self, label: str) -> Menu
  def clear(self) -> void
  def popup(self, x: int = -1, y: int = -1) -> void

class VStack
  x: int
  y: int
  gap: int
  def __init__(self, x: int = 16, y: int = 16, gap: int = 8)
  def next_y(self, height: int) -> int

class HStack
  x: int
  y: int
  gap: int
  def __init__(self, x: int = 16, y: int = 16, gap: int = 8)
  def next_x(self, width: int) -> int

class LayoutRect
  x: int
  y: int
  w: int
  h: int
  def __init__(self, x: int = 0, y: int = 0, w: int = 0, h: int = 0)
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
  def __eq__(self, other: LayoutRect) -> bool

class _LayoutItem
  kind: int
  ctrl: ptr
  tag: str
  fixed: int
  weight: int
  min_size: int
  max_size: int
  cross_size: int
  align: str
  halign: str
  valign: str
  margin_l: int
  margin_t: int
  margin_r: int
  margin_b: int
  visible: bool
  vbox_child: VBox?
  hbox_child: HBox?
  grid_child: GridLayout?
  row: int
  col: int
  row_span: int
  col_span: int
  rect: LayoutRect
  def __init__(self, kind: int, ctrl: ptr, tag: str, fixed: int, weight: int, min_size: int, max_size: int, cross_size: int, align: str, margin: int = 0)

class VBox
  pad_l: int
  pad_t: int
  pad_r: int
  pad_b: int
  gap: int
  justify: str
  align_items: str
  items: list[_LayoutItem]
  def __init__(self, padding: int = 12, gap: int = 8, justify: str = "start", align_items: str = "stretch")
  def set_padding(self, left: int, top: int, right: int, bottom: int) -> VBox
  def set_gap(self, gap: int) -> VBox
  def set_justify(self, mode: str) -> VBox
  def set_align_items(self, align: str) -> VBox
  def add(self, ctrl: ptr, height: int = 0, weight: int = 1, min_height: int = 0, max_height: int = 0, width: int = 0, align: str = "", margin: int = 0, tag: str = "") -> VBox
  def add_spacer(self, weight: int = 1, height: int = 0) -> VBox
  def add_vbox(self, child: VBox, height: int = 0, weight: int = 1, min_height: int = 0, max_height: int = 0, margin: int = 0) -> VBox
  def add_hbox(self, child: HBox, height: int = 0, weight: int = 1, min_height: int = 0, max_height: int = 0, margin: int = 0) -> VBox
  def add_grid(self, child: GridLayout, height: int = 0, weight: int = 1, min_height: int = 0, max_height: int = 0, margin: int = 0) -> VBox
  def set_visible(self, tag: str, visible: bool) -> VBox
  def apply(self, x: int, y: int, w: int, h: int, apply_bounds: bool = True) -> void
  def rect_of(self, tag: str) -> LayoutRect?

class HBox
  pad_l: int
  pad_t: int
  pad_r: int
  pad_b: int
  gap: int
  justify: str
  align_items: str
  items: list[_LayoutItem]
  def __init__(self, padding: int = 0, gap: int = 8, justify: str = "start", align_items: str = "stretch")
  def set_padding(self, left: int, top: int, right: int, bottom: int) -> HBox
  def set_gap(self, gap: int) -> HBox
  def set_justify(self, mode: str) -> HBox
  def set_align_items(self, align: str) -> HBox
  def add(self, ctrl: ptr, width: int = 0, weight: int = 1, min_width: int = 0, max_width: int = 0, height: int = 0, align: str = "", margin: int = 0, tag: str = "") -> HBox
  def add_spacer(self, weight: int = 1, width: int = 0) -> HBox
  def add_vbox(self, child: VBox, width: int = 0, weight: int = 1, min_width: int = 0, max_width: int = 0, margin: int = 0) -> HBox
  def add_hbox(self, child: HBox, width: int = 0, weight: int = 1, min_width: int = 0, max_width: int = 0, margin: int = 0) -> HBox
  def add_grid(self, child: GridLayout, width: int = 0, weight: int = 1, min_width: int = 0, max_width: int = 0, margin: int = 0) -> HBox
  def set_visible(self, tag: str, visible: bool) -> HBox
  def apply(self, x: int, y: int, w: int, h: int, apply_bounds: bool = True) -> void
  def rect_of(self, tag: str) -> LayoutRect?

class GridLayout
  rows: int
  cols: int
  pad_l: int
  pad_t: int
  pad_r: int
  pad_b: int
  hgap: int
  vgap: int
  row_fixed: list[int]
  row_weights: list[int]
  row_mins: list[int]
  row_maxs: list[int]
  col_fixed: list[int]
  col_weights: list[int]
  col_mins: list[int]
  col_maxs: list[int]
  items: list[_LayoutItem]
  def __init__(self, rows: int, cols: int, padding: int = 12, hgap: int = 8, vgap: int = 8)
  def set_padding(self, left: int, top: int, right: int, bottom: int) -> GridLayout
  def set_gaps(self, hgap: int, vgap: int) -> GridLayout
  def set_col_weight(self, col: int, weight: int) -> GridLayout
  def set_col_fixed(self, col: int, width: int) -> GridLayout
  def set_col_min(self, col: int, min_w: int) -> GridLayout
  def set_col_max(self, col: int, max_w: int) -> GridLayout
  def set_row_weight(self, row: int, weight: int) -> GridLayout
  def set_row_fixed(self, row: int, height: int) -> GridLayout
  def set_row_min(self, row: int, min_h: int) -> GridLayout
  def set_row_max(self, row: int, max_h: int) -> GridLayout
  def add(self, ctrl: ptr, row: int, col: int, row_span: int = 1, col_span: int = 1, width: int = 0, height: int = 0, halign: str = "stretch", valign: str = "stretch", margin: int = 0, tag: str = "") -> GridLayout
  def add_vbox(self, child: VBox, row: int, col: int, row_span: int = 1, col_span: int = 1, margin: int = 0) -> GridLayout
  def add_hbox(self, child: HBox, row: int, col: int, row_span: int = 1, col_span: int = 1, margin: int = 0) -> GridLayout
  def set_visible(self, tag: str, visible: bool) -> GridLayout
  def apply(self, x: int, y: int, w: int, h: int, apply_bounds: bool = True) -> void
  def rect_of(self, tag: str) -> LayoutRect?

class PropertyGrid
  handle: ptr
  def add_category(self, name: str) -> void
  def add_text(self, key: str, value: str = "") -> void
  def add_choice(self, key: str, options: list[str], selected: str = "") -> void
  def add_bool(self, key: str, value: bool = False) -> void
  def get(self, key: str) -> str
  def set(self, key: str, value: str) -> void
  def on_change(self, cb: ptr) -> void
  def on_change_fn(self, cb: () -> void) -> void
  def hwnd(self) -> ptr

class HtmlLite
  handle: ptr
  def set_html(self, html: str) -> void
  def set_css(self, css: str) -> void
  def set_bg(self, r: int, g: int, b: int) -> void
  def scroll_to_top(self) -> void
  def scroll_to_y(self, y: int) -> void
  def scroll_to_anchor(self, id: str) -> void
  def scroll_y(self) -> int
  def content_height(self) -> int
  def set_base_dir(self, dir: str) -> void
  def on_link(self, cb: ptr) -> void
  def on_hover_link(self, cb: ptr) -> void
  def set_zoom(self, scale: float) -> void
  def get_zoom(self) -> float
  def plain_text(self) -> str
  def copy_text(self) -> void
  def find(self, query: str) -> int
  def find_next(self) -> int
  def clear_find(self) -> void
  def hwnd(self) -> ptr
def rgba(r: int, g: int, b: int, a: int = 255) -> int
def rgb(r: int, g: int, b: int) -> int

class Canvas
  handle: ptr
  def hwnd(self) -> ptr
  def invalidate(self) -> void
  def width(self) -> int
  def height(self) -> int
  def on_paint(self, cb: ptr) -> void
  def on_mouse_down(self, cb: ptr) -> void
  def on_mouse_up(self, cb: ptr) -> void
  def on_mouse_move(self, cb: ptr) -> void
  def on_mouse_wheel(self, cb: ptr) -> void
  def on_double_click(self, cb: ptr) -> void
  def on_mouse_leave(self, cb: ptr) -> void
  def on_key_down(self, cb: ptr) -> void
  def on_key_up(self, cb: ptr) -> void
  def on_resize(self, cb: ptr) -> void
  def start_animation(self, fps: int, on_tick: ptr) -> void
  def stop_animation(self) -> void
  def save(self) -> void
  def restore(self) -> void
  def translate(self, dx: float, dy: float) -> void
  def rotate(self, degrees: float) -> void
  def scale(self, sx: float, sy: float) -> void
  def reset_transform(self) -> void
  def clip_rect(self, x: float, y: float, w: float, h: float) -> void
  def reset_clip(self) -> void
  def set_antialias(self, enabled: bool) -> void
  def clear(self, color: int) -> void
  def set_stroke(self, color: int, width: float = 1.5) -> void
  def set_dash(self, style: str = "solid") -> void
  def set_line_cap(self, cap: str = "round") -> void
  def set_line_join(self, join: str = "round") -> void
  def set_fill(self, color: int) -> void
  def set_linear_gradient(self, x1: float, y1: float, x2: float, y2: float, color1: int, color2: int) -> void
  def set_font(self, family: str = "Segoe UI", size: float = 14.0, bold: bool = False, italic: bool = False) -> void
  def point(self, x: float, y: float, radius: float = 3.0) -> void
  def line(self, x1: float, y1: float, x2: float, y2: float) -> void
  def rect(self, x: float, y: float, w: float, h: float, filled: bool = False, stroked: bool = True) -> void
  def round_rect(self, x: float, y: float, w: float, h: float, radius: float = 10.0, filled: bool = False, stroked: bool = True) -> void
  def ellipse(self, x: float, y: float, w: float, h: float, filled: bool = False, stroked: bool = True) -> void
  def circle(self, cx: float, cy: float, r: float, filled: bool = False, stroked: bool = True) -> void
  def arc(self, x: float, y: float, w: float, h: float, start_deg: float, sweep_deg: float) -> void
  def pie(self, x: float, y: float, w: float, h: float, start_deg: float, sweep_deg: float, filled: bool = True, stroked: bool = True) -> void
  def bezier(self, x1: float, y1: float, cx1: float, cy1: float, cx2: float, cy2: float, x2: float, y2: float) -> void
  def polyline(self, pts: list[tuple[float, float]], closed: bool = False, filled: bool = False) -> void
  def curve(self, pts: list[tuple[float, float]], tension: float = 0.5) -> void
  def closed_curve(self, pts: list[tuple[float, float]], tension: float = 0.5, filled: bool = False, stroked: bool = True) -> void
  def text(self, s: str, x: float, y: float, color: int) -> void
  def text_aligned(self, s: str, x: float, y: float, w: float, h: float, color: int, align: str = "left", valign: str = "top") -> void
  def measure_text(self, s: str) -> tuple[float, float]
  def draw_image(self, path: str, x: float, y: float, w: float = 0.0, h: float = 0.0) -> void
  def save_bmp(self, path: str) -> bool
def register_class(class_name: str, wndproc: ptr, bg_rgb: int = -1) -> bool
def def_window_proc(hwnd: ptr, msg: int, wp: int, lp: int) -> int
def send_message(hwnd: ptr, msg: int, wp: int = 0, lp: int = 0) -> int
def send_message_ptr(hwnd: ptr, msg: int, wp: int, lp: ptr) -> int
def post_message(hwnd: ptr, msg: int, wp: int = 0, lp: int = 0) -> void
def subclass(hwnd: ptr, proc: ptr, subclass_id: int = 1) -> bool
def def_subclass_proc(hwnd: ptr, msg: int, wp: int, lp: int) -> int
def remove_subclass(hwnd: ptr, subclass_id: int = 1) -> void

class CustomControl
  win_handle: ptr
  handle: ptr
  def hwnd(self) -> ptr
  def id(self) -> int
  def send_message(self, msg: int, wp: int = 0, lp: int = 0) -> int
  def send_message_ptr(self, msg: int, wp: int, lp: ptr) -> int
  def post_message(self, msg: int, wp: int = 0, lp: int = 0) -> void
  def on_command(self, code: int, cb: ptr) -> void
  def on_notify(self, code: int, cb: ptr) -> void
  def notify_parent(self, code: int) -> int
  def command_parent(self, code: int) -> int
  def subclass(self, proc: ptr, subclass_id: int = 1) -> bool
  def remove_subclass(self, subclass_id: int = 1) -> void
  def text(self) -> str
  def set_text(self, s: str) -> void
  def set_bounds(self, x: int, y: int, w: int, h: int) -> void
  def set_enabled(self, enabled: bool) -> void
  def set_visible(self, visible: bool) -> void
  def invalidate(self) -> void
  def focus(self) -> void
  def set_timer(self, timer_id: int, ms: int) -> void
  def kill_timer(self, timer_id: int) -> void

class CodeEditor
  handle: ptr
  def hwnd(self) -> ptr
  def set_text(self, text: str) -> void
  def text(self) -> str
  def line_count(self) -> int
  def get_line(self, line: int) -> str
  def set_language(self, lang: str) -> void
  def set_custom_keywords(self, keywords: list[str], types: list[str] = [], line_comment: str = "#") -> void
  def set_theme(self, theme: str) -> void
  def set_color(self, role: str, rgb: int) -> void
  def set_font(self, family: str, size: int = 11) -> void
  def set_tab_size(self, n: int) -> void
  def set_read_only(self, read_only: bool) -> void
  def set_show_line_numbers(self, show: bool) -> void
  def goto_line(self, line: int, col: int = 1) -> void
  def cursor_line(self) -> int
  def cursor_col(self) -> int
  def caret_screen_x(self) -> int
  def caret_screen_y(self) -> int
  def selected_text(self) -> str
  def insert_text(self, text: str) -> void
  def undo(self) -> void
  def redo(self) -> void
  def copy(self) -> void
  def cut(self) -> void
  def paste(self) -> void
  def select_all(self) -> void
  def set_marker(self, line: int, kind: int = 1) -> void
  def get_marker(self, line: int) -> int
  def clear_markers(self) -> void
  def add_diagnostic(self, line: int, col_start: int, col_end: int, severity: int = 1, message: str = "") -> void
  def clear_diagnostics(self) -> void
  def add_inlay_hint(self, line_1based: int, col_1based: int, label: str) -> void
  def clear_inlay_hints(self) -> void
  def find(self, query: str) -> int
  def find_next(self) -> int
  def clear_search(self) -> void
  def on_change(self, cb: ptr) -> void
  def on_change_fn(self, cb: () -> void) -> void
  def on_cursor(self, cb: ptr) -> void
  def on_gutter_click(self, cb: ptr) -> void
  def on_save(self, cb: ptr) -> void
  def on_hover(self, cb: ptr) -> void
  def show_tooltip(self, text: str) -> void
  def show_caret_tooltip(self, text: str) -> void
  def add_context_item(self, label: str, cb: ptr) -> void
  def add_context_separator(self) -> void
  def clear_context_menu(self) -> void
  def focus(self) -> void
  def invalidate(self) -> void

class Panel
  handle: ptr
  def hwnd(self) -> ptr
  def set_visible(self, visible: bool) -> void
  def label(self, text: str, x: int, y: int, w: int = 200, h: int = 24) -> Label
  def button(self, text: str, x: int, y: int, w: int = 100, h: int = 28, on_click: ptr = fn_ptr(_noop_click)) -> Button
  def button_fn(self, text: str, x: int, y: int, w: int, h: int, on_click: () -> void) -> Button
  def input(self, text: str = "", x: int = 16, y: int = 16, w: int = 220, h: int = 26) -> Input
  def textarea(self, text: str = "", x: int = 16, y: int = 16, w: int = 220, h: int = 72) -> Input
  def select(self, options: list[str], x: int, y: int, w: int = 160, h: int = 26) -> Input
  def checkbox(self, text: str, x: int, y: int, w: int = 160, h: int = 24, checked: bool = False) -> Checkbox
  def progress(self, x: int, y: int, w: int = 220, h: int = 20, pct: int = 0) -> Progress
  def slider(self, x: int, y: int, w: int = 200, h: int = 28, min_val: int = 0, max_val: int = 100, value: int = 50, on_change: ptr = fn_ptr(_noop_click)) -> Slider
  def slider_fn(self, x: int, y: int, w: int, h: int, min_val: int, max_val: int, value: int, on_change: () -> void) -> Slider
  def table(self, columns: list[str], x: int, y: int, w: int, h: int) -> Table
  def treeview(self, x: int, y: int, w: int, h: int) -> TreeView
  def groupbox(self, title: str, x: int, y: int, w: int, h: int) -> ptr
  def panel(self, x: int, y: int, w: int, h: int, border: bool = False) -> Panel
  def tabs(self, names: list[str], x: int, y: int, w: int, h: int) -> Tabs
  def propgrid(self, x: int, y: int, w: int, h: int) -> PropertyGrid
  def html_lite(self, x: int, y: int, w: int, h: int) -> HtmlLite
  def canvas(self, x: int, y: int, w: int, h: int) -> Canvas
  def code_editor(self, x: int, y: int, w: int, h: int) -> CodeEditor
  def create_control(self, class_name: str, text: str = "", style: int = 0, ex_style: int = 0, x: int = 0, y: int = 0, w: int = 160, h: int = 28, ctrl_id: int = 0) -> CustomControl
  def dock_host(self, x: int, y: int, w: int, h: int) -> DockHost
  def anchor(self, ctrl_handle: ptr, left: bool = True, top: bool = True, right: bool = False, bottom: bool = False) -> void
  def fill(self, ctrl_handle: ptr) -> void
  def image_view(self, hbmp: ptr, img_w: int, img_h: int) -> ptr
  def fill_below(self, ctrl_handle: ptr, top_px: int) -> void

class Splitter
  handle: ptr
  def left(self) -> Panel
  def right(self) -> Panel
  def top(self) -> Panel
  def bottom(self) -> Panel
  def hwnd(self) -> ptr

class Tabs
  handle: ptr
  def page(self, idx: int) -> Panel
  def hwnd(self) -> ptr

class DockHost
  handle: ptr
  def add_pane(self, title: str, side: str = "left", size: int = 220) -> Panel
  def add_tab_pane(self, target_idx: int, title: str) -> Panel
  def tabify(self, pane_idx: int, target_idx: int) -> void
  def select_pane(self, idx: int) -> void
  def show_pane(self, idx: int) -> void
  def close_pane(self, idx: int) -> void
  def float_pane(self, idx: int) -> void
  def dock_pane(self, idx: int, side: str) -> void
  def pane_count(self) -> int
  def set_pane_title(self, idx: int, title: str) -> void
  def zone_size(self, side: str) -> int
  def active_pane(self, side: str) -> int
  def on_tab_change(self, cb: ptr) -> void
  def add_tab_context_item(self, label: str, cb: ptr) -> void
  def add_tab_context_separator(self) -> void
  def center(self) -> Panel
  def hwnd(self) -> ptr

class Reply
  def ok(self, value: str) -> void
  def ok_json(self, value: json.Json) -> void
  def err(self, message: str) -> void

class Window
  handle: ptr
  def __init__(self, title: str, width: int = 760, height: int = 480, _handle: ptr = None)
  def hwnd(self) -> ptr
  def set_title(self, title: str) -> void
  def x(self) -> int
  def y(self) -> int
  def width(self) -> int
  def height(self) -> int
  def set_bounds(self, x: int, y: int, w: int, h: int) -> void
  def on_resize(self, cb: ptr) -> void
  def on_resize_fn(self, cb: (int, int) -> void) -> void
  def clear_resize(self) -> void
  def set_vbox(self, layout: VBox) -> void
  def set_hbox(self, layout: HBox) -> void
  def set_grid(self, layout: GridLayout) -> void
  def label(self, text: str, x: int, y: int, w: int = 200, h: int = 24) -> Label
  def button(self, text: str, x: int, y: int, w: int = 100, h: int = 28, on_click: ptr = fn_ptr(_noop_click)) -> Button
  def button_fn(self, text: str, x: int, y: int, w: int, h: int, on_click: () -> void) -> Button
  def input(self, text: str = "", x: int = 16, y: int = 16, w: int = 220, h: int = 26) -> Input
  def checkbox(self, text: str, x: int, y: int, w: int = 160, h: int = 24, checked: bool = False) -> Checkbox
  def progress(self, x: int, y: int, w: int = 220, h: int = 20, pct: int = 0) -> Progress
  def textarea(self, text: str = "", x: int = 16, y: int = 16, w: int = 220, h: int = 72) -> Input
  def select(self, options: list[str], x: int, y: int, w: int = 160, h: int = 26) -> Input
  def slider(self, x: int, y: int, w: int = 200, h: int = 28, min_val: int = 0, max_val: int = 100, value: int = 50, on_change: ptr = fn_ptr(_noop_click)) -> Slider
  def slider_fn(self, x: int, y: int, w: int, h: int, min_val: int, max_val: int, value: int, on_change: () -> void) -> Slider
  def table(self, columns: list[str], x: int, y: int, w: int, h: int) -> Table
  def treeview(self, x: int, y: int, w: int, h: int) -> TreeView
  def set_icon(self, icon: ptr) -> void
  def toolbar(self) -> Toolbar
  def statusbar(self) -> StatusBar
  def image(self, img: ptr, x: int, y: int, w: int, h: int, is_icon: bool = False) -> ptr
  def groupbox(self, title: str, x: int, y: int, w: int, h: int) -> ptr
  def panel(self, x: int, y: int, w: int, h: int, border: bool = False) -> Panel
  def splitter(self, x: int, y: int, w: int, h: int, vertical: bool = True, split_pos: int = 220) -> Splitter
  def tabs(self, names: list[str], x: int, y: int, w: int, h: int) -> Tabs
  def propgrid(self, x: int, y: int, w: int, h: int) -> PropertyGrid
  def html_lite(self, x: int, y: int, w: int, h: int) -> HtmlLite
  def canvas(self, x: int, y: int, w: int, h: int) -> Canvas
  def code_editor(self, x: int, y: int, w: int, h: int) -> CodeEditor
  def create_control(self, class_name: str, text: str = "", style: int = 0, ex_style: int = 0, x: int = 0, y: int = 0, w: int = 160, h: int = 28, ctrl_id: int = 0) -> CustomControl
  def dock_host(self, x: int, y: int, w: int, h: int) -> DockHost
  def menu(self, title: str) -> Menu
  def anchor(self, ctrl_handle: ptr, left: bool = True, top: bool = True, right: bool = False, bottom: bool = False) -> void
  def fill(self, ctrl_handle: ptr) -> void
  def image_view(self, hbmp: ptr, img_w: int, img_h: int) -> ptr
  def fill_below(self, ctrl_handle: ptr, top_px: int) -> void
  def set_timer(self, interval_ms: int, cb: ptr) -> int
  def set_timer_fn(self, interval_ms: int, cb: () -> void) -> int
  def kill_timer(self, timer_id: int) -> void
  def center_on_screen(self) -> void
  def set_min_size(self, min_w: int, min_h: int) -> void
  def maximize(self) -> void
  def minimize(self) -> void
  def restore(self) -> void
  def set_dark_titlebar(self, enabled: bool = True) -> void
  def on_close(self, cb: ptr) -> void
  def on_close_fn(self, cb: () -> void) -> void
  def on_close_confirm_fn(self, cb: () -> bool) -> void
  def set_tooltip(self, ctrl_hwnd: ptr, text: str) -> void
  def on_drop_files(self, cb: ptr) -> void
  def on_drop_files_fn(self, cb: (str) -> void) -> void
  def add_shortcut(self, vk: int, cb: ptr, ctrl: bool = False, shift: bool = False, alt: bool = False) -> void
  def popup_menu(self) -> Menu
  def completion_popup(self, items: list[str], x: int, y: int, on_pick: ptr) -> void
  def completion_hide(self) -> void
  def dialog(self, title: str, width: int = 400, height: int = 260, resizable: bool = False) -> Window
  def show(self) -> void
  def is_alive(self) -> bool
  def show_modal(self) -> int  # hides on exit & defers HWND destroy so child values remain readable
  def end_modal(self, result: int = 0) -> void
  def release_callbacks(self) -> void
  def close(self) -> void
  def on_command(self, ctrl_hwnd: ptr, code: int, cb: ptr) -> void
  def set_theme(self, name: str) -> void
  def run(self) -> void
  def __exit__(self) -> void
```

## `std/http`

```ruby
# NewPy Standard Library: http (HTTP/HTTPS client, URL helpers, and lightweight HTTP/1.1 server)
def status_text(code: int) -> str

class Response
  status: int
  headers: dict[str, str]
  content: bytes
  body: str
  ok: bool
  url: str
  def text(self) -> str
  def reason(self) -> str
  def header(self, name: str, default: str = "") -> str
  def content_type(self) -> str
  def is_redirect(self) -> bool
  def is_client_error(self) -> bool
  def is_server_error(self) -> bool
  def raise_for_status(self) -> Response
  def save_to(self, path: str) -> void
  def json(self) -> json.Json
  def try_json(self) -> Result[json.Json, str]
def url_encode(text: str) -> str
def url_decode(text: str) -> str
def build_query(params: dict[str, str]) -> str
def parse_query(qs: str) -> dict[str, str]
def parse_query_multi(qs: str) -> dict[str, list[str]]
def append_query(url: str, params: dict[str, str]) -> str

class Url
  scheme: str
  host: str
  port: int
  path: str
  query: str
  fragment: str
  def query_params(self) -> dict[str, str]
  def to_str(self) -> str
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
def parse_url(url: str) -> Url
def basic_auth_header(user: str, password: str) -> str
def bearer_auth_header(token: str) -> str
def request_bytes(method: str, url: str, body: bytes = b"", headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def request(method: str, url: str, body: str = "", headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def get(url: str, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def delete(url: str, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def head(url: str, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def post(url: str, body: str = "", headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def put(url: str, body: str = "", headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def patch(url: str, body: str = "", headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def post_bytes(url: str, body: bytes, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def post_form(url: str, form: dict[str, str], headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def post_json(url: str, data: json.Json, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def put_json(url: str, data: json.Json, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def patch_json(url: str, data: json.Json, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response
def get_json(url: str, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> json.Json
def download(url: str, path: str, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response

class FormFile
  field: str
  filename: str
  content: bytes
  content_type: str
def form_file(field: str, filename: str, content: bytes, content_type: str = "application/octet-stream") -> FormFile
def form_file_path(field: str, path: str, content_type: str = "application/octet-stream") -> FormFile
def build_multipart(fields: dict[str, str]? = None, files: list[FormFile]? = None, boundary: str = "----NewPyFormBoundary7MA4YWxkTrZu0gW") -> tuple[bytes, str]
def post_multipart(url: str, fields: dict[str, str]? = None, files: list[FormFile]? = None, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Response

class Client
  base_url: str
  headers: dict[str, str]
  cookies: dict[str, str]
  timeout_ms: int
  follow_redirects: bool
  max_redirects: int
  verify_tls: bool
  proxy: str
  max_retries: int
  retry_backoff_ms: int
  def set_header(self, name: str, value: str) -> void
  def set_bearer(self, token: str) -> void
  def set_basic_auth(self, user: str, password: str) -> void
  def set_cookie(self, name: str, value: str) -> void
  def get_cookie(self, name: str, default: str = "") -> str
  def clear_cookies(self) -> void
  def set_follow_redirects(self, enabled: bool, max_redirects: int = 10) -> void
  def set_verify_tls(self, verify: bool) -> void
  def set_proxy(self, proxy: str) -> void
  def set_retry(self, max_retries: int, backoff_ms: int = 200) -> void
  def close(self) -> void
  def __exit__(self) -> void
  def request_bytes(self, method: str, path: str, body: bytes = b"", headers: dict[str, str]? = None) -> Response
  def request(self, method: str, path: str, body: str = "", headers: dict[str, str]? = None) -> Response
  def get(self, path: str, headers: dict[str, str]? = None) -> Response
  def delete(self, path: str, headers: dict[str, str]? = None) -> Response
  def head(self, path: str, headers: dict[str, str]? = None) -> Response
  def post(self, path: str, body: str = "", headers: dict[str, str]? = None) -> Response
  def put(self, path: str, body: str = "", headers: dict[str, str]? = None) -> Response
  def patch(self, path: str, body: str = "", headers: dict[str, str]? = None) -> Response
  def post_form(self, path: str, form: dict[str, str], headers: dict[str, str]? = None) -> Response
  def post_multipart(self, path: str, fields: dict[str, str]? = None, files: list[FormFile]? = None, headers: dict[str, str]? = None) -> Response
  def post_json(self, path: str, data: json.Json, headers: dict[str, str]? = None) -> Response
  def put_json(self, path: str, data: json.Json, headers: dict[str, str]? = None) -> Response
  def patch_json(self, path: str, data: json.Json, headers: dict[str, str]? = None) -> Response
  def get_json(self, path: str, headers: dict[str, str]? = None) -> json.Json
  def download(self, path: str, dst_path: str, headers: dict[str, str]? = None) -> Response
  def try_get(self, path: str, headers: dict[str, str]? = None) -> Result[Response, str]
  def try_post(self, path: str, body: str = "", headers: dict[str, str]? = None) -> Result[Response, str]
  def try_put(self, path: str, body: str = "", headers: dict[str, str]? = None) -> Result[Response, str]
  def try_patch(self, path: str, body: str = "", headers: dict[str, str]? = None) -> Result[Response, str]
  def try_delete(self, path: str, headers: dict[str, str]? = None) -> Result[Response, str]
  def try_post_json(self, path: str, data: json.Json, headers: dict[str, str]? = None) -> Result[Response, str]
  def try_get_json(self, path: str, headers: dict[str, str]? = None) -> Result[json.Json, str]
  def try_download(self, path: str, dst_path: str, headers: dict[str, str]? = None) -> Result[Response, str]
def client(base_url: str = "", timeout_ms: int = 30000, proxy: str = "") -> Client

class ServerRequest
  method: str
  path: str
  raw_path: str
  query: str
  version: str
  headers: dict[str, str]
  content: bytes
  body: str
  params: dict[str, str]
  def __init__(self, method: str, path: str, raw_path: str, query: str, version: str, headers: dict[str, str], content: bytes, body: str, params: dict[str, str]? = None)
  def header(self, name: str, default: str = "") -> str
  def param(self, name: str, default: str = "") -> str
  def query_params(self) -> dict[str, str]
  def query_params_multi(self) -> dict[str, list[str]]
  def cookies(self) -> dict[str, str]
  def json(self) -> json.Json
  def try_json(self) -> Result[json.Json, str]

class ServerResponse
  status: int
  headers: dict[str, str]
  content: bytes
  extra_headers: list[str]
  def __init__(self, status: int, headers: dict[str, str], content: bytes)
  def set_header(self, name: str, value: str) -> void
  def add_header(self, name: str, value: str) -> void
  def set_cookie(self, name: str, value: str, path: str = "/", http_only: bool = True, secure: bool = False, same_site: str = "", max_age: int = -1) -> void
  def to_bytes(self) -> bytes
def text_response(body: str, status: int = 200) -> ServerResponse
def html_response(body: str, status: int = 200) -> ServerResponse
def json_response(data: json.Json, status: int = 200) -> ServerResponse
def bytes_response(data: bytes, content_type: str = "application/octet-stream", status: int = 200) -> ServerResponse
def redirect_response(location: str, status: int = 302) -> ServerResponse
def read_request(conn: net.TcpStream, max_body_bytes: int = 16777216) -> ServerRequest
def write_response(conn: net.TcpStream, resp: ServerResponse) -> void
def try_request(method: str, url: str, body: str = "", headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Result[Response, str]
def try_get(url: str, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Result[Response, str]
def try_post(url: str, body: str = "", headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Result[Response, str]
def try_put(url: str, body: str = "", headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Result[Response, str]
def try_patch(url: str, body: str = "", headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Result[Response, str]
def try_delete(url: str, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Result[Response, str]
def try_post_json(url: str, data: json.Json, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Result[Response, str]
def try_get_json(url: str, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Result[json.Json, str]
def try_download(url: str, path: str, headers: dict[str, str]? = None, timeout_ms: int = 30000) -> Result[Response, str]
def try_read_request(conn: net.TcpStream, max_body_bytes: int = 16777216) -> Result[ServerRequest, str]
def mime_type_for(file_path: str) -> str
def file_response(file_path: str, status: int = 200) -> ServerResponse
def static_file_response(root_dir: str, req_path: str) -> ServerResponse

class SseEvent
  event: str
  data: str
  id: str
  retry_ms: int
  def __init__(self, data: str, event: str = "", id: str = "", retry_ms: int = -1)
  def format(self) -> str
  def json(self) -> json.Json
  def try_json(self) -> Result[json.Json, str]

class SseWriter
  def __init__(self, conn: net.TcpStream, extra_headers: dict[str, str]? = None)
  def send(self, data: str, event: str = "", id: str = "", retry_ms: int = -1) -> bool
  def send_event(self, ev: SseEvent) -> bool
  def send_json(self, value: json.Json, event: str = "", id: str = "") -> bool
  def comment(self, text: str = "ping") -> bool
  def is_open(self) -> bool
  def close(self) -> void
  def __exit__(self) -> void

class SseStream
  status: int
  headers: dict[str, str]
  def header(self, name: str, default: str = "") -> str
  def next_event(self) -> SseEvent?
  def close(self) -> void
  def __exit__(self) -> void

def open_sse(host: str, port: int, path: str = "/", headers: dict[str, str]? = None, timeout_ms: int = 10000) -> SseStream
def open_sse_post(host: str, port: int, path: str, body: str = "", headers: dict[str, str]? = None, timeout_ms: int = 10000) -> SseStream
def try_open_sse(host: str, port: int, path: str = "/", headers: dict[str, str]? = None, timeout_ms: int = 10000) -> Result[SseStream, str]

class Route
  method: str
  pattern: str
  handler: (ServerRequest) -> ServerResponse

class Server
  host: str
  port: int
  max_body_bytes: int
  def route(self, method: str, pattern: str, handler: (ServerRequest) -> ServerResponse) -> void
  def get(self, pattern: str, handler: (ServerRequest) -> ServerResponse) -> void
  def post(self, pattern: str, handler: (ServerRequest) -> ServerResponse) -> void
  def put(self, pattern: str, handler: (ServerRequest) -> ServerResponse) -> void
  def patch(self, pattern: str, handler: (ServerRequest) -> ServerResponse) -> void
  def delete(self, pattern: str, handler: (ServerRequest) -> ServerResponse) -> void
  def sse_route(self, method: str, pattern: str, handler: (ServerRequest, SseWriter) -> void) -> void
  def sse(self, pattern: str, handler: (ServerRequest, SseWriter) -> void) -> void
  def static_dir(self, url_prefix: str, root_dir: str) -> void
  def dispatch(self, req: ServerRequest) -> ServerResponse
  def listen(self) -> int
  def handle_one(self) -> bool
  def serve_n(self, count: int) -> void
  def serve(self) -> void
  def serve_threaded(self) -> void
  def stop(self) -> void
  def close(self) -> void
  def __exit__(self) -> void
def server(host: str = "127.0.0.1", port: int = 0) -> Server
```

## `std/image`

```ruby
# NewPy Standard Library: image (Pillow-inspired native RGBA image module)
# Windows: SIMD-accelerated WIC (PNG, JPEG, BMP, GIF, TIFF, ICO, WebP) + HBITMAP bridge
# POSIX:   BMP codec fallback

class Color
  r: int
  g: int
  b: int
  a: int
  def __init__(self, r: int, g: int, b: int, a: int = 255)
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
  def __eq__(self, other: Color) -> bool

class Image
  handle: ptr
  def is_valid(self) -> bool
  def width(self) -> int
  def height(self) -> int
  def close(self) -> void
  def clone(self) -> Image
  def save(self, path: str, quality: int = 90) -> bool
  def get_pixel(self, x: int, y: int) -> Color
  def set_pixel(self, x: int, y: int, r: int, g: int, b: int, a: int = 255) -> void
  def resize(self, new_w: int, new_h: int, mode: int = 1) -> Image
  def thumbnail(self, max_w: int, max_h: int, mode: int = 1) -> Image
  def crop(self, x: int, y: int, w: int, h: int) -> Image
  def flip_h(self) -> Image
  def flip_v(self) -> Image
  def rotate_90(self, times: int = 1) -> Image
  def paste(self, src: Image, x: int, y: int, alpha_blend: bool = True) -> Image
  def grayscale(self) -> Image
  def invert(self) -> Image
  def brightness(self, factor: float) -> Image
  def contrast(self, factor: float) -> Image
  def blur(self, radius: int = 2) -> Image
  def sharpen(self, amount: float = 1.0) -> Image
  def fill_rect(self, x: int, y: int, w: int, h: int, r: int, g: int, b: int, a: int = 255) -> Image
  def draw_rect(self, x: int, y: int, w: int, h: int, r: int, g: int, b: int, a: int = 255, thickness: int = 1) -> Image
  def draw_line(self, x0: int, y0: int, x1: int, y1: int, r: int, g: int, b: int, a: int = 255) -> Image
  def draw_circle(self, cx: int, cy: int, radius: int, r: int, g: int, b: int, a: int = 255, filled: bool = True) -> Image
  def rotate(self, degrees: float, expand: bool = True) -> Image
  def draw_text(self, x: int, y: int, text: str, font: str = "Segoe UI", size: int = 18, r: int = 255, g: int = 255, b: int = 255, a: int = 255) -> Image
  def to_bytes(self, fmt: str = "png", quality: int = 90) -> bytes
  def to_hbitmap(self) -> ptr
  def to_preview_hbitmap(self) -> ptr
def from_bytes(data: bytes) -> Image
def new(w: int, h: int, r: int = 0, g: int = 0, b: int = 0, a: int = 255) -> Image
def open(path: str) -> Image
def try_open(path: str) -> Result[Image, str]
def try_from_bytes(data: bytes) -> Result[Image, str]
```

## `std/io`

```ruby
# NewPy Standard Library: io (streams and console I/O)
def read_line() -> str
def try_read_line() -> str?
def prompt(msg: str) -> str
def read_all() -> str
def read_bytes(max_bytes: int = -1) -> bytes
def read_lines() -> list[str]
def prompt_default(msg: str, default: str) -> str
def prompt_int(msg: str, default: int = 0) -> int
def prompt_int_strict(msg: str) -> int
def prompt_float(msg: str, default: float = 0.0) -> float
def prompt_float_strict(msg: str) -> float
def confirm(msg: str, default: bool = False) -> bool
def confirm_strict(msg: str) -> bool
def stdin_is_tty() -> bool
def stdout_is_tty() -> bool
def stderr_is_tty() -> bool
def is_tty() -> bool
def write(s: str) -> void
def writeln(s: str) -> void
def write_bytes(data: bytes) -> void
def ewrite(s: str) -> void
def ewriteln(s: str) -> void
def ewrite_bytes(data: bytes) -> void
def flush() -> void
def eflush() -> void
```

## `std/json`

```ruby

enum Json
  Null
  Bool(bool)
  Int(int)
  Float(float)
  Str(str)
  Array(list[Json])
  Object(dict[str, Json])

class _JsonParser
  src: str
  n: int
  pos: int
  def __init__(self, src: str)
  def skip_ws(self) -> void
  def expect_word(self, word: str) -> void
  def parse_hex4(self) -> int
  def parse_string(self) -> str
  def parse_number(self) -> Json
  def parse_array(self) -> Json
  def parse_object(self) -> Json
  def parse_value(self) -> Json
def parse(text: str) -> Json
def load(path: str) -> Json
def stringify(val: Json, indent: int = 0) -> str
def dump(path: str, val: Json, indent: int = 2) -> void
def is_null(v: Json) -> bool
def get(v: Json, key: str) -> Json?
def at(v: Json, idx: int) -> Json?
def as_str(v: Json) -> str?
def as_int(v: Json) -> int?
def as_float(v: Json) -> float?
def as_bool(v: Json) -> bool?
def as_array(v: Json) -> list[Json]?
def as_object(v: Json) -> dict[str, Json]?
def get_str(v: Json, key: str, default: str = "") -> str
def get_int(v: Json, key: str, default: int = 0) -> int
def get_float(v: Json, key: str, default: float = 0.0) -> float
def get_bool(v: Json, key: str, default: bool = False) -> bool
def try_parse(text: str) -> Result[Json, str]
def try_load(path: str) -> Result[Json, str]

impl Json
  def is_null(self) -> bool
  def get(self, key: str) -> Json?
  def at(self, index: int) -> Json?
  def as_str(self) -> str?
  def as_int(self) -> int?
  def as_float(self) -> float?
  def as_bool(self) -> bool?
  def as_array(self) -> list[Json]?
  def as_object(self) -> dict[str, Json]?
  def get_str(self, key: str, default: str = "") -> str
  def get_int(self, key: str, default: int = 0) -> int
  def get_float(self, key: str, default: float = 0.0) -> float
  def get_bool(self, key: str, default: bool = False) -> bool
  def stringify(self, indent: int = 0) -> str
```

## `std/log`

```ruby
# NewPy Standard Library: log (Structured, Thread-Safe, Multi-Sink Logging)
TRACE = 10
DEBUG = 20
INFO = 30
WARN = 40
ERROR = 50
FATAL = 60
OFF = 100

def level_name(level: int) -> str
def parse_level(name: str, default: int = INFO) -> int

class Record
  timestamp: str
  level: int
  level_str: str
  logger: str
  message: str
  fields: dict[str, str]
  thread_id: int

def format_text(rec: Record, colored: bool = False, show_thread: bool = False) -> str
def format_json(rec: Record) -> str

class Sink
  def write(self, rec: Record, show_thread: bool = False) -> void
  def records(self) -> list[Record]
  def lines(self) -> list[str]
  def clear(self) -> void
  def count(self) -> int

def console_sink(use_stderr: bool = True, colored: bool = True, json_mode: bool = False, min_level: int = TRACE) -> Sink
def file_sink(path: str, json_mode: bool = False, min_level: int = TRACE, max_bytes: int = 0, max_backups: int = 3) -> Sink
def memory_sink(min_level: int = TRACE, json_mode: bool = False) -> Sink
def callback_sink(handler: (Record) -> void, min_level: int = TRACE) -> Sink

class Logger
  name: str
  def __init__(self, name: str = "app", level: int = INFO)
  def set_level(self, level: int) -> void
  def get_level(self) -> int
  def is_enabled(self, level: int) -> bool
  def set_utc(self, use_utc: bool) -> void
  def set_show_thread(self, show: bool) -> void
  def add_sink(self, sink: Sink) -> void
  def clear_sinks(self) -> void
  def with_field(self, key: str, val: str) -> Logger
  def with_fields(self, fields: dict[str, str]) -> Logger
  def child(self, sub_name: str, extra_fields: dict[str, str]? = None) -> Logger
  def log(self, level: int, msg: str, fields: dict[str, str]? = None) -> void
  def trace(self, msg: str, fields: dict[str, str]? = None) -> void
  def debug(self, msg: str, fields: dict[str, str]? = None) -> void
  def info(self, msg: str, fields: dict[str, str]? = None) -> void
  def warn(self, msg: str, fields: dict[str, str]? = None) -> void
  def error(self, msg: str, fields: dict[str, str]? = None) -> void
  def fatal(self, msg: str, fields: dict[str, str]? = None) -> void
  def timed(self, msg: str, body: () -> void, level: int = INFO, fields: dict[str, str]? = None) -> int
  def close(self) -> void
  def __exit__(self) -> void

def new(name: str = "app", level: int = INFO) -> Logger
def default_logger() -> Logger
def configure(level: int = INFO, json_mode: bool = False, file_path: str = "", max_bytes: int = 0, max_backups: int = 3, use_stderr: bool = True, colored: bool = True) -> Logger
def configure_from_env(env_var: str = "LOG_LEVEL", default_level: int = INFO) -> Logger
def get_logger(name: str) -> Logger
def set_level(level: int) -> void
def trace(msg: str, fields: dict[str, str]? = None) -> void
def debug(msg: str, fields: dict[str, str]? = None) -> void
def info(msg: str, fields: dict[str, str]? = None) -> void
def warn(msg: str, fields: dict[str, str]? = None) -> void
def error(msg: str, fields: dict[str, str]? = None) -> void
def fatal(msg: str, fields: dict[str, str]? = None) -> void
```

## `std/math`

```ruby
# NewPy Standard Library: math
def sqrt(x: float) -> float
def sin(x: float) -> float
def cos(x: float) -> float
def tan(x: float) -> float
def asin(x: float) -> float
def acos(x: float) -> float
def atan(x: float) -> float
def atan2(y: float, x: float) -> float
def exp(x: float) -> float
def log(x: float) -> float
def log2(x: float) -> float
def log10(x: float) -> float
def floor(x: float) -> float
def ceil(x: float) -> float
def round(x: float) -> float
def trunc(x: float) -> float
def pow(x: float, y: float) -> float
def hypot(x: float, y: float) -> float
def fabs(x: float) -> float
def isnan(x: float) -> bool
def isinf(x: float) -> bool
def degrees(rad: float) -> float
def radians(deg: float) -> float
def clamp(x, lo, hi)
def lerp(a: float, b: float, t: float) -> float
def gcd(a: int, b: int) -> int
def lcm(a: int, b: int) -> int
def is_finite(x: float) -> bool
def is_close(a: float, b: float, rel_tol: float = 0.000000001, abs_tol: float = 0.0) -> bool
def sign(x: float) -> int
def remap(x: float, in_lo: float, in_hi: float, out_lo: float, out_hi: float) -> float
def factorial(n: int) -> int
def comb(n: int, k: int) -> int
def mean(xs: list[float]) -> float
def median(xs: list[float]) -> float
def stdev(xs: list[float]) -> float
```

## `std/mcp`

```ruby
# NewPy Standard Library: mcp (Model Context Protocol Server — Stdio, Streamable HTTP & SSE)
PROTOCOL_VERSION: str
ERR_PARSE: int
ERR_INVALID_REQUEST: int
ERR_METHOD_NOT_FOUND: int
ERR_INVALID_PARAMS: int
ERR_INTERNAL: int

def prop_str(description: str = "") -> json.Json
def prop_int(description: str = "") -> json.Json
def prop_num(description: str = "") -> json.Json
def prop_bool(description: str = "") -> json.Json
def prop_array(item_schema: json.Json, description: str = "") -> json.Json
def prop_enum(values: list[str], description: str = "") -> json.Json
def schema_object(properties: dict[str, json.Json], required: list[str] = []) -> json.Json
def text_content(text: str) -> json.Json
def json_content(val: json.Json) -> json.Json
def image_content(base64_data: str, mime_type: str) -> json.Json
def resource_content(uri: str, text: str, mime_type: str = "text/plain") -> json.Json
def tool_result(text: str, is_error: bool = False) -> json.Json
def tool_json(val: json.Json) -> json.Json
def tool_error(msg: str) -> json.Json

class ToolContext
  progress_token: json.Json?
  def notify(self, method: str, params: json.Json) -> void
  def progress(self, progress: float, total: float = 0.0, message: str = "") -> void
  def log(self, level: str, message: str) -> void

class McpHttpServer
  host: str
  port: int
  def broadcast(self, method: str, params: json.Json) -> int
  def is_running(self) -> bool
  def close(self) -> void
  def __exit__(self) -> void

class Server
  name: str
  version: str
  instructions: str
  def __init__(self, name: str, version: str = "1.0.0", instructions: str = "")
  def tool_ctx(self, name: str, description: str, input_schema: json.Json, handler: (json.Json, ToolContext) -> Result[json.Json, str]) -> void
  def tool(self, name: str, description: str, input_schema: json.Json, handler: (json.Json) -> Result[json.Json, str]) -> void
  def tool_text(self, name: str, description: str, input_schema: json.Json, handler: (json.Json) -> Result[str, str]) -> void
  def resource(self, uri: str, name: str, description: str, mime_type: str, reader: () -> Result[str, str]) -> void
  def resource_static(self, uri: str, name: str, content: str, description: str = "", mime_type: str = "text/plain") -> void
  def prompt(self, name: str, description: str, arguments: list[json.Json], handler: (json.Json) -> Result[str, str]) -> void
  def broadcast_notification(self, method: str, params: json.Json) -> int
  def notify_tools_changed(self) -> int
  def notify_resources_changed(self) -> int
  def notify_prompts_changed(self) -> int
  def set_auth_token(self, token: str) -> void
  def allow_origin(self, origin: str) -> void
  def set_allowed_origins(self, origins: list[str]) -> void
  def set_max_body_bytes(self, limit: int) -> void
  def set_max_sse_clients(self, limit: int) -> void
  def set_read_timeout_ms(self, timeout_ms: int) -> void
  def set_max_connections(self, limit: int) -> void
  def set_json_response(self, enabled: bool) -> void
  def remove_tool(self, name: str) -> bool
  def remove_resource(self, uri: str) -> bool
  def remove_prompt(self, name: str) -> bool
  def handle_json(self, msg: json.Json, sink: (json.Json) -> void = ...) -> json.Json?
  def handle_line(self, line: str) -> str?
  def run_stdio(self) -> void
  def start_http(self, host: str = "127.0.0.1", port: int = 0, path: str = "/mcp", sse_path: str = "/sse", messages_path: str = "/messages") -> McpHttpServer
  def serve_http(self, host: str = "127.0.0.1", port: int = 3333, path: str = "/mcp", sse_path: str = "/sse", messages_path: str = "/messages") -> void

def server(name: str, version: str = "1.0.0", instructions: str = "") -> Server
```

## `std/ndarray`

```ruby
# NewPy Standard Library: ndarray (N-D numeric arrays, views, broadcasting & linear algebra)
# Supports f64, f32, and u8 dtypes with zero-copy reshape/transpose/slice views
# and automatic dynamic OpenBLAS acceleration when libopenblas is available.
def has_blas() -> bool

class NdArray
  handle: ptr
  def ndim(self) -> int
  def size(self) -> int
  def shape(self) -> list[int]
  def dtype(self) -> str
  def nbytes(self) -> int
  def data_ptr(self) -> ptr
  def is_contiguous(self) -> bool
  def __getitem__(self, idx: int) -> float
  def __setitem__(self, idx: int, val: float) -> void
  def __getitem2__(self, r: int, c: int) -> float
  def __setitem2__(self, r: int, c: int, val: float) -> void
  def at(self, r: int, c: int) -> float
  def set_at(self, r: int, c: int, val: float) -> void
  def copy(self) -> NdArray
  def contiguous(self) -> NdArray
  def astype(self, dtype: str) -> NdArray
  def reshape(self, shape: list[int]) -> NdArray
  def flatten(self) -> NdArray
  def transpose(self) -> NdArray
  def row(self, idx: int) -> NdArray
  def slice(self, start: int, stop: int) -> NdArray
  def __add__(self, other: NdArray) -> NdArray
  def __sub__(self, other: NdArray) -> NdArray
  def __mul__(self, other: NdArray) -> NdArray
  def __truediv__(self, other: NdArray) -> NdArray
  def __radd__(self, s: float) -> NdArray
  def __rsub__(self, s: float) -> NdArray
  def __rmul__(self, s: float) -> NdArray
  def __rtruediv__(self, s: float) -> NdArray
  def __neg__(self) -> NdArray
  def __eq__(self, other: NdArray) -> bool
  def add_scalar(self, s: float) -> NdArray
  def sub_scalar(self, s: float) -> NdArray
  def scale(self, s: float) -> NdArray
  def div_scalar(self, s: float) -> NdArray
  def pow(self, exp: float) -> NdArray
  def abs(self) -> NdArray
  def sqrt(self) -> NdArray
  def exp(self) -> NdArray
  def log(self) -> NdArray
  def sin(self) -> NdArray
  def cos(self) -> NdArray
  def clip(self, lo: float, hi: float) -> NdArray
  def sum(self) -> float
  def mean(self) -> float
  def std(self) -> float
  def min(self) -> float
  def max(self) -> float
  def norm(self) -> float
  def argmin(self) -> int
  def argmax(self) -> int
  def sum_axis(self, axis: int) -> NdArray
  def mean_axis(self, axis: int) -> NdArray
  def dot(self, other: NdArray) -> float
  def matmul(self, other: NdArray) -> NdArray
  def to_list(self) -> list[float]
  def to_2d(self) -> list[list[float]]
  def to_bytes(self) -> bytes
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
def zeros(shape: list[int], dtype: str = "f64") -> NdArray
def ones(shape: list[int], dtype: str = "f64") -> NdArray
def full(shape: list[int], val: float, dtype: str = "f64") -> NdArray
def arange(start: float, stop: float, step: float = 1.0) -> NdArray
def linspace(start: float, stop: float, n: int = 50) -> NdArray
def eye(n: int, dtype: str = "f64") -> NdArray
def from_list(xs: list[float], dtype: str = "f64") -> NdArray
def from_2d(rows: list[list[float]], dtype: str = "f64") -> NdArray
def from_bytes(data: bytes, shape: list[int], dtype: str = "u8") -> NdArray
def rand(shape: list[int]) -> NdArray
def randn(shape: list[int]) -> NdArray
def dot(a: NdArray, b: NdArray) -> float
def matmul(a: NdArray, b: NdArray) -> NdArray
def det(a: NdArray) -> float
def solve(a: NdArray, b: NdArray) -> NdArray
def inv(a: NdArray) -> NdArray
def seed(s: int) -> void
def allclose(a: NdArray, b: NdArray, rtol: float = 0.00001, atol: float = 0.00000001) -> bool
def hstack(arrays: list[NdArray]) -> NdArray
def vstack(arrays: list[NdArray]) -> NdArray
def try_solve(a: NdArray, b: NdArray) -> Result[NdArray, str]
def try_inv(a: NdArray) -> Result[NdArray, str]
```

## `std/net`

```ruby
# NewPy Standard Library: net (TCP, UDP, DNS, Polling & Address Utilities)

class TcpStream
  def fd(self) -> int
  def send(self, data: bytes) -> int
  def send_all(self, data: bytes) -> void
  def send_str(self, text: str) -> void
  def recv(self, max_bytes: int = 4096) -> bytes
  def try_recv(self, max_bytes: int = 4096) -> bytes?
  def try_send(self, data: bytes) -> int?
  def peek(self, max_bytes: int = 4096) -> bytes
  def recv_str(self, max_bytes: int = 4096) -> str
  def recv_exact(self, nbytes: int) -> bytes
  def recv_all(self, max_bytes: int = 16777216) -> bytes
  def recv_until(self, delim: bytes, max_bytes: int = 65536) -> bytes
  def recv_line(self, max_bytes: int = 65536) -> str
  def wait_readable(self, timeout_ms: int = 0) -> bool
  def wait_writable(self, timeout_ms: int = 0) -> bool
  def set_timeout(self, timeout_ms: int) -> void
  def set_nodelay(self, enabled: bool = True) -> void
  def set_keepalive(self, enabled: bool = True) -> void
  def set_nonblocking(self, enabled: bool = True) -> void
  def shutdown_write(self) -> void
  def shutdown_read(self) -> void
  def local_addr(self) -> str
  def local_port(self) -> int
  def peer_addr(self) -> str
  def peer_port(self) -> int
  def peer_endpoint(self) -> str
  def set_recv_buffer_size(self, size: int) -> void
  def set_send_buffer_size(self, size: int) -> void
  def set_ttl(self, ttl: int) -> void
  def set_linger(self, enabled: bool, seconds: int = 0) -> void
  def bytes_available(self) -> int
  def send_frame(self, data: bytes) -> void
  def recv_frame(self, max_bytes: int = 16777216) -> bytes?
  def is_open(self) -> bool
  def close(self) -> void

class TlsStream
  def fd(self) -> int
  def send(self, data: bytes) -> int
  def send_all(self, data: bytes) -> void
  def send_str(self, text: str) -> void
  def recv(self, max_bytes: int = 4096) -> bytes
  def peek(self, max_bytes: int = 4096) -> bytes
  def recv_str(self, max_bytes: int = 4096) -> str
  def recv_exact(self, nbytes: int) -> bytes
  def recv_all(self, max_bytes: int = 16777216) -> bytes
  def recv_until(self, delim: bytes, max_bytes: int = 65536) -> bytes
  def recv_line(self, max_bytes: int = 65536) -> str
  def send_frame(self, data: bytes) -> void
  def recv_frame(self, max_bytes: int = 16777216) -> bytes?
  def pending(self) -> int
  def protocol_version(self) -> str
  def wait_readable(self, timeout_ms: int = 0) -> bool
  def wait_writable(self, timeout_ms: int = 0) -> bool
  def set_timeout(self, timeout_ms: int) -> void
  def set_read_timeout(self, timeout_ms: int) -> void
  def set_write_timeout(self, timeout_ms: int) -> void
  def set_nodelay(self, enabled: bool = True) -> void
  def set_keepalive(self, enabled: bool = True) -> void
  def local_addr(self) -> str
  def local_port(self) -> int
  def local_endpoint(self) -> str
  def peer_addr(self) -> str
  def peer_port(self) -> int
  def peer_endpoint(self) -> str
  def shutdown(self) -> void
  def is_open(self) -> bool
  def close(self) -> void

class BufferedStream
  def fd(self) -> int
  def buffered(self) -> int
  def read(self, max_bytes: int = 4096) -> bytes
  def read_exact(self, nbytes: int) -> bytes
  def read_until(self, delim: bytes, max_bytes: int = 65536) -> bytes
  def read_line(self, max_bytes: int = 65536) -> str
  def write(self, data: bytes) -> void
  def write_str(self, text: str) -> void
  def send_frame(self, data: bytes) -> void
  def recv_frame(self, max_bytes: int = 16777216) -> bytes?
  def close(self) -> void

class TcpListener
  def fd(self) -> int
  def accept(self) -> TcpStream
  def accept_timeout(self, timeout_ms: int) -> TcpStream?
  def try_accept(self) -> TcpStream?
  def wait_readable(self, timeout_ms: int = 0) -> bool
  def set_timeout(self, timeout_ms: int) -> void
  def set_nonblocking(self, enabled: bool = True) -> void
  def set_recv_buffer_size(self, size: int) -> void
  def set_send_buffer_size(self, size: int) -> void
  def local_addr(self) -> str
  def local_port(self) -> int
  def is_open(self) -> bool
  def close(self) -> void
  def serve(self, handler: (TcpStream) -> void, max_connections: int = 0) -> void
  def serve_threaded(self, handler: (TcpStream) -> void, max_connections: int = 0) -> void

class UdpSocket
  def fd(self) -> int
  def send_to(self, data: bytes, host: str, port: int) -> int
  def send_str_to(self, text: str, host: str, port: int) -> int
  def recv_from(self, max_bytes: int = 65535) -> tuple[bytes, str, int]
  def recv_str_from(self, max_bytes: int = 65535) -> tuple[str, str, int]
  def try_recv_from(self, max_bytes: int = 65535) -> tuple[bytes, str, int]?
  def connect(self, host: str, port: int) -> void
  def send(self, data: bytes) -> int
  def send_str(self, text: str) -> int
  def recv(self, max_bytes: int = 65535) -> bytes
  def recv_str(self, max_bytes: int = 65535) -> str
  def try_recv(self, max_bytes: int = 65535) -> bytes?
  def peer_addr(self) -> str
  def peer_port(self) -> int
  def peer_endpoint(self) -> str
  def set_recv_buffer_size(self, size: int) -> void
  def set_send_buffer_size(self, size: int) -> void
  def set_ttl(self, ttl: int) -> void
  def bytes_available(self) -> int
  def wait_readable(self, timeout_ms: int = 0) -> bool
  def set_timeout(self, timeout_ms: int) -> void
  def set_broadcast(self, enabled: bool = True) -> void
  def join_multicast(self, group: str, iface: str = "0.0.0.0") -> void
  def leave_multicast(self, group: str, iface: str = "0.0.0.0") -> void
  def set_multicast_ttl(self, ttl: int) -> void
  def set_multicast_loop(self, enabled: bool = True) -> void
  def set_nonblocking(self, enabled: bool = True) -> void
  def local_addr(self) -> str
  def local_port(self) -> int
  def is_open(self) -> bool
  def close(self) -> void
def tcp_connect(host: str, port: int, timeout_ms: int = 30000) -> TcpStream
def tcp_listen(host: str, port: int, backlog: int = 128) -> TcpListener
def udp_bind(host: str, port: int) -> UdpSocket
def udp_open() -> UdpSocket
class PollEvent
  fd: int
  readable: bool
  writable: bool
  closed: bool
  error: bool

class Poller
  def add(self, fd: int, read: bool = True, write: bool = False) -> void
  def modify(self, fd: int, read: bool = True, write: bool = False) -> void
  def remove(self, fd: int) -> bool
  def count(self) -> int
  def wait(self, timeout_ms: int = 0) -> list[PollEvent]
  def close(self) -> void

def poller() -> Poller
def buffered(stream: TcpStream, chunk_size: int = 4096) -> BufferedStream
def poll_readable(fds: list[int], timeout_ms: int = 0) -> list[int]
def resolve(host: str) -> list[str]
def resolve_v4(host: str) -> list[str]
def resolve_v6(host: str) -> list[str]
def resolve_one(host: str) -> str
def reverse_dns(ip: str) -> str
def try_reverse_dns(ip: str) -> Result[str, str]
def hostname() -> str
def is_ipv4(addr: str) -> bool
def is_ipv6(addr: str) -> bool
def is_ip(addr: str) -> bool
def is_loopback(addr: str) -> bool
def is_private(addr: str) -> bool
def join_host_port(host: str, port: int) -> str
def split_host_port(addr: str) -> tuple[str, int]
def try_tcp_connect(host: str, port: int, timeout_ms: int = 5000) -> Result[TcpStream, str]
def tls_connect(host: str, port: int, timeout_ms: int = 30000, verify: bool = True) -> TlsStream
def tls_upgrade(stream: TcpStream, server_name: str, verify: bool = True) -> TlsStream
def try_tls_connect(host: str, port: int, timeout_ms: int = 5000, verify: bool = True) -> Result[TlsStream, str]
def try_tls_upgrade(stream: TcpStream, server_name: str, verify: bool = True) -> Result[TlsStream, str]
def try_tcp_listen(host: str = "127.0.0.1", port: int = 0, backlog: int = 128) -> Result[TcpListener, str]
def try_udp_bind(host: str = "127.0.0.1", port: int = 0) -> Result[UdpSocket, str]
def try_resolve(host: str) -> Result[list[str], str]
```

## `std/os`

```ruby
# NewPy Standard Library: os (Environment, Process, System Info, Standard Dirs, RAII Helpers)
def getenv(name: str) -> str?
def setenv(name: str, value: str) -> bool
def unsetenv(name: str) -> bool
def environ() -> dict[str, str]
def getcwd() -> str
def chdir(dir: str) -> bool
def system(cmd: str) -> int
def pid() -> int
def ppid() -> int
def cpu_count() -> int
def exe_path() -> str
def hostname() -> str
def username() -> str
def path_sep() -> str
def line_sep() -> str
def capture(cmd: str) -> tuple[int, str]
def home_dir() -> str
def config_dir() -> str
def cache_dir() -> str
def data_dir() -> str
def getenv_or(name: str, default: str) -> str
def temp_dir() -> str
def has_env(name: str) -> bool
def require_env(name: str) -> str
def getenv_int(name: str, default: int = 0) -> int
def getenv_float(name: str, default: float = 0.0) -> float
def getenv_bool(name: str, default: bool = False) -> bool
def getenv_list(name: str, sep: str = ",") -> list[str]
def expand_vars(s: str) -> str
def which(program: str) -> str?
def is_windows() -> bool
def is_linux() -> bool
def is_macos() -> bool
def try_capture(cmd: str) -> Result[tuple[int, str], str]

class TempEnv
  name: str
  def __init__(self, name: str, value: str?)
  def close(self) -> void
  def __exit__(self) -> void

def temp_env(name: str, value: str?) -> TempEnv

class TempCwd
  prev_dir: str
  def __init__(self, dir: str)
  def close(self) -> void
  def __exit__(self) -> void

def temp_cwd(dir: str) -> TempCwd
```

## `std/path`

```ruby
def is_abs(p: str) -> bool
def join(a: str, b: str) -> str
def basename(p: str) -> str
def dirname(p: str) -> str
def ext(p: str) -> str
def stem(p: str) -> str
def normalize(p: str) -> str
def join_all(parts: list[str]) -> str
def abspath(p: str) -> str
def split_ext(p: str) -> tuple[str, str]
def with_ext(p: str, new_ext: str) -> str
def expand_user(p: str) -> str
def relpath(p: str, base: str = "") -> str
def split(p: str) -> tuple[str, str]
def parent(p: str) -> str
def to_posix(p: str) -> str
def with_name(p: str, new_name: str) -> str
def parts(p: str) -> list[str]
def common_prefix(paths: list[str]) -> str
```

## `std/pdf`

```ruby
# NewPy Standard Library: pdf (Dynamic PDFium wrapper — inspect members, extract/search text, render pages)
# Requires pdfium.dll (Windows) / libpdfium.so (Linux) / libpdfium.dylib (macOS) at runtime.
def is_available() -> bool
def load_library(path: str) -> bool

class Bookmark
  title: str
  page: int
  depth: int
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str

class TextRect
  left: float
  top: float
  right: float
  bottom: float
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str

class SearchMatch
  page: int
  index: int
  length: int
  snippet: str
  rects: list[TextRect]
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str

class Page
  handle: ptr
  index: int
  def width(self) -> float
  def height(self) -> float
  def char_count(self) -> int
  def text(self) -> str
  def text_range(self, start: int, count: int) -> str
  def text_in_rect(self, left: float, top: float, right: float, bottom: float) -> str
  def search(self, query: str, match_case: bool = False) -> list[int]
  def search_matches(self, query: str, match_case: bool = False, whole_word: bool = False) -> list[SearchMatch]
  def render_rgba(self, width: int, height: int, bg_r: int = 255, bg_g: int = 255, bg_b: int = 255) -> bytes
  def render_bmp(self, path: str, dpi: int = 150) -> bool
  def close(self) -> void
  def __exit__(self) -> void
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str

class Document
  handle: ptr
  def page_count(self) -> int
  def meta(self, tag: str) -> str
  def title(self) -> str
  def author(self) -> str
  def metadata(self) -> dict[str, str]
  def bookmarks(self) -> list[Bookmark]
  def page(self, index: int) -> Page
  def page_texts(self) -> list[str]
  def extract_all_text(self, page_sep: str = "\n\n") -> str
  def search(self, query: str, match_case: bool = False, whole_word: bool = False, max_results: int = 200) -> list[SearchMatch]
  def close(self) -> void
  def __exit__(self) -> void
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
def open(path: str, password: str = "") -> Document
def open_bytes(data: bytes, password: str = "") -> Document
def try_open(path: str, password: str = "") -> Result[Document, str]
def try_open_bytes(data: bytes, password: str = "") -> Result[Document, str]
```

## `std/py`

```ruby
# NewPy Standard Library: py (Dynamic CPython Bridge — zero static dependency)
def is_available() -> bool
def init(dll_path: str = "") -> void
def exec(code: str) -> void
def eval(expr: str) -> PyObj
def import_module(name: str) -> PyObj
def from_str(s: str) -> PyObj
def from_int(v: int) -> PyObj
def from_float(v: float) -> PyObj
def from_bool(v: bool) -> PyObj
def none() -> PyObj

class PyObj
  handle: ptr
  def attr(self, name: str) -> PyObj
  def call(self, args: list[PyObj] = []) -> PyObj
  def call_method(self, name: str, args: list[PyObj] = []) -> PyObj
  def to_str(self) -> str
  def to_int(self) -> int
  def to_float(self) -> float
  def to_bool(self) -> bool
  def is_none(self) -> bool
  def len(self) -> int
  def item(self, idx: int) -> PyObj
  def get(self, key: str) -> PyObj
  def to_list(self) -> list[PyObj]
  def to_str_list(self) -> list[str]
  def keys(self) -> list[str]
  def to_dict(self) -> dict[str, PyObj]
  def release(self) -> void
  def __exit__(self) -> void
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
def try_init(dll_path: str = "") -> Result[bool, str]
def try_exec(code: str) -> Result[bool, str]
def try_eval(expr: str) -> Result[PyObj, str]
def try_import_module(name: str) -> Result[PyObj, str]
```

## `std/random`

```ruby
# NewPy Standard Library: random
def seed(s: int) -> void
def randint(lo: int, hi: int) -> int
def randrange(start: int, stop: int, step: int = 1) -> int
def random() -> float
def uniform(lo: float, hi: float) -> float
def gauss(mu: float = 0.0, sigma: float = 1.0) -> float
def randbool() -> bool
def choice[T](xs: list[T]) -> T
def choices[T](xs: list[T], k: int) -> list[T]
def weighted_choice[T](xs: list[T], weights: list[float]) -> T
def shuffle[T](xs: list[T]) -> void
def sample[T](xs: list[T], k: int) -> list[T]
def rand_bytes(n: int) -> bytes
def rand_hex(n_bytes: int) -> str
def rand_str(n: int, alphabet: str = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") -> str
```

## `std/re`

```ruby
# NewPy Standard Library: re (Regular Expressions)

class Match
  def group(self, idx: int = 0) -> str
  def groups(self) -> list[str]
  def start(self, idx: int = 0) -> int
  def stop(self, idx: int = 0) -> int
  def span(self, idx: int = 0) -> tuple[int, int]
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str

class Regex
  pattern: str
  flags: int
  def match_start(self, text: str, pos: int = 0) -> Match?
  def full_match(self, text: str) -> Match?
  def search(self, text: str, pos: int = 0) -> Match?
  def find_all(self, text: str) -> list[Match]
  def sub_fn(self, text: str, repl_fn: (Match) -> str, count: int = 0) -> str
  def sub(self, repl: str, text: str, count: int = 0) -> str
  def split(self, text: str, maxsplit: int = 0) -> list[str]
def compile(pattern: str, flags: int = 0) -> Regex
def match_start(pattern: str, text: str, flags: int = 0) -> Match?
def full_match(pattern: str, text: str, flags: int = 0) -> Match?
def search(pattern: str, text: str, flags: int = 0) -> Match?
def find_all(pattern: str, text: str, flags: int = 0) -> list[Match]
def sub(pattern: str, repl: str, text: str, count: int = 0, flags: int = 0) -> str
def split(pattern: str, text: str, maxsplit: int = 0, flags: int = 0) -> list[str]
def escape(text: str) -> str
def try_compile(pattern: str, flags: int = 0) -> Result[Regex, str]
def sub_fn(pattern: str, text: str, repl_fn: (Match) -> str, count: int = 0, flags: int = 0) -> str
```

## `std/scintilla`

```ruby
# NewPy Standard Library: scintilla
# Optional dynamic Scintilla.dll / SciLexer.dll code editor control for std/gui.
# Zero compile-time dependency; shares NewPy's built-in incremental syntax
# highlighter via SCLEX_CONTAINER so NewPy/Python/C/JS/JSON/SQL/HTML work
# even with bare Scintilla.dll (no Lexilla.dll required).
def load(dll_path: str = "") -> bool
def is_available() -> bool
def dll_path() -> str

class ScintillaEditor
  handle: ptr
  def is_valid(self) -> bool
  def hwnd(self) -> ptr
  def send(self, msg: int, wp: int = 0, lp: int = 0) -> int
  def set_text(self, text: str) -> void
  def text(self) -> str
  def length(self) -> int
  def line_count(self) -> int
  def get_line(self, line: int) -> str
  def find_text(self, query: str, from_pos: int = 0) -> int
  def set_language(self, lang: str) -> void
  def set_theme(self, theme: str) -> void
  def set_font(self, family: str, size: int = 11) -> void
  def set_tab_size(self, n: int) -> void
  def set_read_only(self, read_only: bool) -> void
  def is_read_only(self) -> bool
  def is_modified(self) -> bool
  def set_save_point(self) -> void
  def clear_undo_buffer(self) -> void
  def set_word_wrap(self, enabled: bool) -> void
  def set_line_numbers(self, visible: bool, width_px: int = 44) -> void
  def set_whitespace_visible(self, visible: bool) -> void
  def set_eol_visible(self, visible: bool) -> void
  def set_zoom(self, zoom: int) -> void
  def zoom(self) -> int
  def goto_line(self, line: int) -> void
  def goto_pos(self, pos: int) -> void
  def cursor_pos(self) -> int
  def cursor_line(self) -> int
  def cursor_col(self) -> int
  def selection_range(self) -> tuple[int, int]
  def set_selection(self, start: int, end_pos: int) -> void
  def selected_text(self) -> str
  def replace_selection(self, replacement: str) -> void
  def undo(self) -> void
  def redo(self) -> void
  def copy(self) -> void
  def cut(self) -> void
  def paste(self) -> void
  def select_all(self) -> void
  def set_marker(self, line: int, kind: int = 1) -> void
  def clear_markers(self) -> void
  def add_diagnostic(self, line: int, col_start: int, col_end: int, severity: int = 1) -> void
  def clear_diagnostics(self) -> void
  def on_change(self, cb: ptr) -> void
  def on_cursor(self, cb: ptr) -> void
  def on_gutter_click(self, cb: ptr) -> void
  def on_change_fn(self, cb: () -> void) -> void
  def on_cursor_fn(self, cb: (int, int) -> void) -> void
  def on_gutter_click_fn(self, cb: (int) -> void) -> void
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
def create(parent_handle: ptr, x: int, y: int, w: int, h: int) -> ScintillaEditor
def try_create(parent_handle: ptr, x: int, y: int, w: int, h: int) -> Result[ScintillaEditor, str]
```

## `std/soup`

```ruby
def unescape(s: str) -> str
def escape(s: str) -> str

class Element
  tag: str
  text_val: str
  attrs: dict[str, str]
  children: list[Element]
  parent: Element?
  def __init__(self, tag: str, text_val: str = "")
  def attr(self, name: str, default_val: str = "") -> str
  def has_attr(self, name: str) -> bool
  def has_class(self, cls: str) -> bool
  def prev_sibling(self) -> Element?
  def next_sibling(self) -> Element?
  def text(self) -> str
  def stripped_text(self) -> str
  def element_children(self) -> list[Element]
  def classes(self) -> list[str]
  def links(self) -> list[str]
  def images(self) -> list[str]
  def table_rows(self) -> list[list[str]]
  def inner_html(self) -> str
  def outer_html(self) -> str
  def find_all(self, tag: str) -> list[Element]
  def find(self, tag: str) -> Element?
  def find_by_id(self, id_val: str) -> Element?
  def find_by_class(self, cls: str) -> list[Element]
  def select(self, selector: str) -> list[Element]
  def select_one(self, selector: str) -> Element?
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
def parse(html: str) -> Element
def parse_file(path: str) -> Element
def try_parse(html: str) -> Result[Element, str]
def try_parse_file(path: str) -> Result[Element, str]
```

## `std/subprocess`

```ruby
# NewPy Standard Library: subprocess (Process Execution, Pipe Capture & Popen)

class CompletedProcess
  returncode: int
  stdout: str
  stderr: str
  def ok(self) -> bool
  def output(self) -> str
  def lines(self) -> list[str]
  def check(self) -> CompletedProcess
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
def run(args: list[str], cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> CompletedProcess
def check_output(args: list[str], cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> str
def shell(command: str, cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> CompletedProcess
def shell_output(command: str, cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> str
def run_bytes(args: list[str], cwd: str = "", input_bytes: bytes = b"", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> CompletedBytes
def call(args: list[str], cwd: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> int
def call_shell(command: str, cwd: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> int
def which(exe_name: str) -> str?
def which_all(exe_name: str) -> list[str]
def quote_arg(arg: str) -> str
def join_args(args: list[str]) -> str

class Popen
  handle: ptr
  def __init__(self, args: list[str], cwd: str = "", raw_cmd: str = "", env: dict[str, str]? = None, clear_env: bool = False, merge_stderr: bool = True)
  def pid(self) -> int
  def poll(self) -> int?
  def is_running(self) -> bool
  def wait(self, timeout_ms: int = 0) -> int
  def terminate(self) -> void
  def kill(self) -> void
  def kill_tree(self) -> void
  def close_stdin(self) -> void
  def close(self) -> void
  def write(self, text: str) -> int
  def write_bytes(self, data: bytes) -> int
  def read_available(self) -> str
  def read_stderr_available(self) -> str
  def read_bytes_available(self, max_bytes: int = 65536) -> bytes
  def read_stderr_bytes_available(self, max_bytes: int = 65536) -> bytes
  def read_line(self, timeout_ms: int = 0) -> str?
  def read_all(self, timeout_ms: int = 0) -> str
  def communicate(self, input_text: str = "", timeout_ms: int = 0) -> CompletedProcess
  def __exit__(self) -> void
def popen_shell(command: str, cwd: str = "", env: dict[str, str]? = None, clear_env: bool = False, merge_stderr: bool = True) -> Popen
def try_run(args: list[str], cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> Result[CompletedProcess, str]
def try_shell(command: str, cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> Result[CompletedProcess, str]
def try_check_output(args: list[str], cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> Result[str, str]
def try_run_bytes(args: list[str], cwd: str = "", input_bytes: bytes = b"", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> Result[CompletedBytes, str]
def run_streaming(args: list[str], on_stdout: (str) -> void, on_stderr: ((str) -> void)? = None, cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> int
def shell_streaming(command: str, on_stdout: (str) -> void, on_stderr: ((str) -> void)? = None, cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> int
def pipeline(cmds: list[list[str]], cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> CompletedProcess
def try_pipeline(cmds: list[list[str]], cwd: str = "", input_text: str = "", timeout_ms: int = 0, env: dict[str, str]? = None, clear_env: bool = False) -> Result[CompletedProcess, str]

class Command
  def arg(self, a: str) -> Command
  def args(self, more: list[str]) -> Command
  def cwd(self, dir: str) -> Command
  def env(self, key: str, val: str) -> Command
  def envs(self, mapping: dict[str, str]) -> Command
  def clear_env(self, clear: bool = True) -> Command
  def input(self, text: str) -> Command
  def timeout(self, timeout_ms: int) -> Command
  def merge_stderr(self, merge: bool = True) -> Command
  def argv(self) -> list[str]
  def run(self) -> CompletedProcess
  def try_run(self) -> Result[CompletedProcess, str]
  def output(self) -> str
  def check_output(self) -> str
  def run_bytes(self, input_bytes: bytes = b"") -> CompletedBytes
  def call(self) -> int
  def spawn(self) -> Popen
  def run_streaming(self, on_stdout: (str) -> void, on_stderr: ((str) -> void)? = None) -> int
def command(program: str) -> Command
```

## `std/sys`

```ruby
# NewPy Standard Library: sys
def args() -> list[str]
def exit(code: int = 0) -> void
def platform() -> str
def arch() -> str
def exe_path() -> str
def gc_collect() -> int
def gc_stats() -> tuple[int, int]
def gc_finalized_count() -> int
def version() -> str
def is_windows() -> bool
def is_linux() -> bool
def is_macos() -> bool
def prog_name() -> str
def cli_args() -> list[str]
def gc_live_objects() -> int
def gc_live_bytes() -> int
```

## `std/thread`

```ruby
# NewPy Standard Library: thread (OS Threads, Mutex, CondVar, RwLock, Atomics, WaitGroup, Channels, ThreadPool)

class Thread
  handle: ptr
  def join(self) -> int
  def try_join(self) -> Result[int, str]
  def detach(self) -> void
  def is_finished(self) -> bool
def spawn(func: ptr, arg: int = 0) -> Thread
def current_id() -> int
def cpu_count() -> int
def sleep_ms(ms: int) -> void
def yield_now() -> void

class Mutex
  handle: ptr
  def __init__(self)
  def lock(self) -> void
  def try_lock(self) -> bool
  def unlock(self) -> void
  def guard(self) -> LockGuard
  def with_lock(self, body: () -> void) -> void
  def close(self) -> void

class LockGuard
  def __init__(self, handle: ptr)
  def unlock(self) -> void
  def __exit__(self) -> void

class CondVar
  handle: ptr
  def __init__(self)
  def wait(self, mu: Mutex) -> void
  def wait_timeout_ms(self, mu: Mutex, ms: int) -> bool
  def notify_one(self) -> void
  def notify_all(self) -> void
  def close(self) -> void

class ReadGuard
  def unlock(self) -> void
  def __exit__(self) -> void

class WriteGuard
  def unlock(self) -> void
  def __exit__(self) -> void

class RwLock
  handle: ptr
  def __init__(self)
  def read_lock(self) -> void
  def try_read_lock(self) -> bool
  def read_unlock(self) -> void
  def write_lock(self) -> void
  def try_write_lock(self) -> bool
  def write_unlock(self) -> void
  def read_guard(self) -> ReadGuard
  def write_guard(self) -> WriteGuard
  def with_read(self, body: () -> void) -> void
  def with_write(self, body: () -> void) -> void
  def close(self) -> void

class AtomicInt
  def __init__(self, initial: int = 0)
  def load(self) -> int
  def store(self, val: int) -> void
  def fetch_add(self, delta: int = 1) -> int
  def fetch_sub(self, delta: int = 1) -> int
  def add(self, delta: int = 1) -> int
  def sub(self, delta: int = 1) -> int
  def inc(self) -> int
  def dec(self) -> int
  def swap(self, val: int) -> int
  def compare_exchange(self, expected: int, desired: int) -> bool

class AtomicBool
  def __init__(self, initial: bool = False)
  def load(self) -> bool
  def store(self, val: bool) -> void
  def swap(self, val: bool) -> bool
  def compare_exchange(self, expected: bool, desired: bool) -> bool

class WaitGroup
  def __init__(self)
  def add(self, delta: int = 1) -> void
  def done(self) -> void
  def pending(self) -> int
  def wait(self) -> void
  def wait_timeout_ms(self, ms: int) -> bool

class Shared[T]
  def __init__(self, initial: T)
  def get(self) -> T
  def set(self, v: T) -> void
  def update(self, f: (T) -> T) -> T

class IntChannel
  handle: ptr
  def __init__(self)
  def send(self, val: int) -> void
  def recv(self) -> int
  def try_recv(self) -> int?
  def recv_timeout_ms(self, ms: int) -> int?
  def len(self) -> int
  def close(self) -> void
  def is_closed(self) -> bool
  def free(self) -> void

class StrChannel
  handle: ptr
  def __init__(self)
  def send(self, val: str) -> void
  def recv(self) -> str
  def try_recv(self) -> str?
  def recv_timeout_ms(self, ms: int) -> str?
  def len(self) -> int
  def close(self) -> void
  def is_closed(self) -> bool
  def free(self) -> void

class Channel[T]
  mu: Mutex
  items: list[T]
  closed: bool
  def __init__(self, capacity: int = 0)
  def send(self, val: T) -> void
  def try_send(self, val: T) -> bool
  def send_timeout_ms(self, val: T, ms: int) -> bool
  def try_recv(self) -> T?
  def drain(self) -> list[T]
  def recv(self) -> T?
  def recv_timeout_ms(self, ms: int) -> T?
  def len(self) -> int
  def capacity(self) -> int
  def close(self) -> void
  def is_closed(self) -> bool

class Event
  def __init__(self, initial: bool = False)
  def set(self) -> void
  def clear(self) -> void
  def is_set(self) -> bool
  def wait(self) -> void
  def wait_timeout_ms(self, ms: int) -> bool

class SemaphoreGuard
  def release(self) -> void
  def __exit__(self) -> void

class Semaphore
  def __init__(self, permits: int = 1)
  def acquire(self) -> void
  def try_acquire(self) -> bool
  def acquire_timeout_ms(self, ms: int) -> bool
  def release(self, n: int = 1) -> void
  def available(self) -> int
  def guard(self) -> SemaphoreGuard

class Barrier
  def __init__(self, parties: int)
  def wait(self) -> int

class Once
  def __init__(self)
  def is_done(self) -> bool
  def call_once(self, f: () -> void) -> bool

class Future[T]
  def is_done(self) -> bool
  def is_ok(self) -> bool
  def is_err(self) -> bool
  def wait(self) -> void
  def wait_timeout_ms(self, ms: int) -> bool
  def get(self) -> T
  def try_get(self) -> Result[T, str]

def spawn_fn(f: () -> void) -> Thread
def spawn_all(fns: list[() -> void]) -> list[Thread]
def join_all(threads: list[Thread]) -> list[int]
def shared[T](initial: T) -> Shared[T]
def spawn_value[T](f: () -> T) -> Future[T]

class ThreadPool
  def __init__(self, workers: int = 0)
  def submit(self, task: () -> void) -> void
  def wait_idle(self) -> void
  def active_workers(self) -> int
  def pending_tasks(self) -> int
  def worker_count(self) -> int
  def shutdown(self) -> void
  def __exit__(self) -> void
  def __str__(self) -> str

def pool(workers: int = 0) -> ThreadPool
def submit_value[T](p: ThreadPool, f: () -> T) -> Future[T]
def parallel_map[T, U](items: list[T], f: (T) -> U, workers: int = 0) -> list[U]
```

## `std/time`

```ruby
# NewPy Standard Library: time (High-resolution clocks, Duration, Instant, Stopwatch, Deadline)
def now_ms() -> int
def now_us() -> int
def now_ns() -> int
def monotonic_ms() -> int
def monotonic_us() -> int
def monotonic_ns() -> int
def sleep_ms(ms: int) -> void
def sleep_us(us: int) -> void
def sleep(secs: float) -> void
def sleep_until_ms(target_monotonic_ms: int) -> void
def now_s() -> float

class Duration
  def __init__(self, us: int)
  def as_us(self) -> int
  def as_ms(self) -> int
  def as_secs(self) -> int
  def as_secs_f(self) -> float
  def abs(self) -> Duration
  def is_zero(self) -> bool
  def is_negative(self) -> bool
  def __add__(self, other: Duration) -> Duration
  def __sub__(self, other: Duration) -> Duration
  def __neg__(self) -> Duration
  def __mul__(self, factor: int) -> Duration
  def __eq__(self, other: Duration) -> bool
  def __lt__(self, other: Duration) -> bool
  def __le__(self, other: Duration) -> bool
  def __gt__(self, other: Duration) -> bool
  def __ge__(self, other: Duration) -> bool
  def __str__(self) -> str

def duration_us(us: int) -> Duration
def duration_ms(ms: int) -> Duration
def duration_secs(s: int) -> Duration
def duration_secs_f(s: float) -> Duration
def duration_mins(m: int) -> Duration
def duration_hours(h: int) -> Duration
def duration_days(d: int) -> Duration

class Instant
  def elapsed(self) -> Duration
  def elapsed_ms(self) -> int
  def elapsed_us(self) -> int
  def elapsed_ns(self) -> int
  def duration_since(self, earlier: Instant) -> Duration
  def add(self, d: Duration) -> Instant
  def __eq__(self, other: Instant) -> bool
  def __lt__(self, other: Instant) -> bool
  def __le__(self, other: Instant) -> bool
  def __gt__(self, other: Instant) -> bool
  def __ge__(self, other: Instant) -> bool

def instant_now() -> Instant

class Stopwatch
  start_ms: int
  def __init__(self)
  def elapsed_ns(self) -> int
  def elapsed_us(self) -> int
  def elapsed_ms(self) -> int
  def elapsed_s(self) -> float
  def lap_ms(self) -> int
  def lap_us(self) -> int
  def pause(self) -> void
  def resume(self) -> void
  def is_running(self) -> bool
  def reset(self) -> void
  def __str__(self) -> str

class Deadline
  end_ms: int
  def __init__(self, duration_ms: int)
  def expired(self) -> bool
  def remaining_ms(self) -> int
  def remaining_s(self) -> float
  def extend_ms(self, extra_ms: int) -> void
  def sleep_remaining(self) -> void
  def __str__(self) -> str

def after_ms(duration_ms: int) -> Deadline
def measure_ms(body: () -> void) -> int
def measure_us(body: () -> void) -> int
def measure_ns(body: () -> void) -> int
def format_duration_us(us: int) -> str
def format_duration(ms: int) -> str
```

## `std/toml`

```ruby
# NewPy Standard Library: toml (TOML parser, serializer & dotted-key helpers)

enum Toml
  Bool(bool)
  Int(int)
  Float(float)
  Str(str)
  Array(list[Toml])
  Table(dict[str, Toml])

class _TomlParser
  src: str
  n: int
  pos: int
  line: int
  def __init__(self, src: str)
  def skip_hspace(self) -> void
  def skip_ws_and_comments(self) -> void
  def skip_line_tail(self) -> void
  def parse_basic_string(self) -> str
  def parse_literal_string(self) -> str
  def parse_simple_key(self) -> str
  def parse_key_path(self) -> list[str]
  def parse_array(self) -> Toml
  def parse_inline_table(self) -> Toml
  def parse_scalar_or_bool(self) -> Toml
  def parse_value(self) -> Toml
  def parse_doc(self) -> Toml
def parse(text: str) -> Toml
def load(path: str) -> Toml
def stringify(val: Toml) -> str
def dump(path: str, val: Toml) -> void
def get(v: Toml, dotted_key: str) -> Toml?
def as_str(v: Toml) -> str?
def as_int(v: Toml) -> int?
def as_float(v: Toml) -> float?
def as_bool(v: Toml) -> bool?
def as_array(v: Toml) -> list[Toml]?
def as_table(v: Toml) -> dict[str, Toml]?
def get_str(v: Toml, key: str, default: str = "") -> str
def get_int(v: Toml, key: str, default: int = 0) -> int
def get_float(v: Toml, key: str, default: float = 0.0) -> float
def get_bool(v: Toml, key: str, default: bool = False) -> bool
def try_parse(text: str) -> Result[Toml, str]
def try_load(path: str) -> Result[Toml, str]

impl Toml
  def get(self, key: str) -> Toml?
  def as_str(self) -> str?
  def as_int(self) -> int?
  def as_float(self) -> float?
  def as_bool(self) -> bool?
  def as_array(self) -> list[Toml]?
  def as_table(self) -> dict[str, Toml]?
  def get_str(self, key: str, default: str = "") -> str
  def get_int(self, key: str, default: int = 0) -> int
  def get_float(self, key: str, default: float = 0.0) -> float
  def get_bool(self, key: str, default: bool = False) -> bool
  def stringify(self) -> str
```

## `std/tui`

```ruby
# NewPy Standard Library: tui (Native Diff-Rendered Terminal UI + Mouse & Widgets)
def fg_rgb(r: int, g: int, b: int) -> str
def bg_rgb(r: int, g: int, b: int) -> str
def fg_256(idx: int) -> str
def bg_256(idx: int) -> str
def is_tty() -> bool
def enter(mouse: int = 0) -> void
def exit() -> void
def enable_mouse(mode: int = 1) -> void
def set_title(title: str) -> void
def size() -> tuple[int, int]
def poll_key(timeout_ms: int = 50) -> str
def write_raw(s: str) -> void
def str_width(s: str) -> int
def str_fit(s: str, max_w: int, ellipsis: bool = True) -> str
def str_pad(s: str, w: int, align: str = "left") -> str

class Event
  kind: str    # "none", "key", "mouse", "resize"
  key: str     # key name when kind == "key"
  action: str  # "down", "up", "drag", "move", "wheel", "dblclick"
  button: str  # "left", "right", "middle", "up", "down", "none"
  x: int
  y: int
  def __init__(self, kind: str, key: str, action: str, button: str, x: int, y: int)
  def is_key(self, name: str = "") -> bool
  def is_mouse(self, action: str = "") -> bool
  def is_click(self, btn: str = "left") -> bool
  def is_resize(self) -> bool
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
def poll_event(timeout_ms: int = 50) -> Event

class Rect
  x: int
  y: int
  w: int
  h: int
  def __init__(self, x: int, y: int, w: int, h: int)
  def contains(self, px: int, py: int) -> bool
  def inset(self, pad: int = 1) -> Rect
  def split_h(self, left_w: int) -> tuple[Rect, Rect]
  def split_v(self, top_h: int) -> tuple[Rect, Rect]
  def pad(self, top: int, right: int, bottom: int, left: int) -> Rect
  def centered(self, w: int, h: int) -> Rect
  def split_cols(self, specs: list[int]) -> list[Rect]
  def split_rows(self, specs: list[int]) -> list[Rect]
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str
  def __eq__(self, other: Rect) -> bool

class Style
  fg: str
  bg: str
  bold: bool
  underline: bool
  reverse: bool
  dim: bool
  def __init__(self, fg: str = "", bg: str = "", bold: bool = False, underline: bool = False, reverse: bool = False, dim: bool = False)
  def sgr(self) -> str

class Theme
  name: str
  fg: str
  bg: str
  muted: str
  accent: str
  border: str
  sel_fg: str
  sel_bg: str
  bar_fg: str
  bar_bg: str
  def __init__(self, name: str, fg: str, bg: str, muted: str, accent: str, border: str, sel_fg: str, sel_bg: str, bar_fg: str, bar_bg: str)
def theme_dark() -> Theme
def theme_light() -> Theme
def theme_nord() -> Theme

class Screen
  handle: ptr
  width: int
  height: int
  def __init__(self, width: int = 0, height: int = 0)
  def rect(self) -> Rect
  def resize(self, width: int, height: int) -> void
  def sync_size(self) -> bool
  def invalidate(self) -> void
  def clear(self, fg: str = "", bg: str = "") -> void
  def clip(self, x: int, y: int, w: int, h: int) -> void
  def reset_clip(self) -> void
  def set_cursor(self, x: int, y: int, visible: bool = True) -> void
  def set_cell(self, x: int, y: int, ch: str, style: str) -> void
  def put(self, x: int, y: int, text: str, fg: str = "", bg: str = "", bold: bool = False, underline: bool = False, reverse: bool = False, dim: bool = False, max_w: int = -1) -> int
  def put_styled(self, x: int, y: int, text: str, style: Style, max_w: int = -1) -> int
  def fill_rect(self, x: int, y: int, w: int, h: int, ch: str = " ", fg: str = "", bg: str = "") -> void
  def restyle(self, x: int, y: int, w: int, h: int, fg: str = "", bg: str = "", bold: bool = False) -> void
  def hline(self, x: int, y: int, w: int, fg: str = "", bg: str = "", ch: str = "─") -> void
  def vline(self, x: int, y: int, h: int, fg: str = "", bg: str = "", ch: str = "│") -> void
  def box(self, x: int, y: int, w: int, h: int, title: str = "", fg: str = CYAN, bg: str = "", double_border: bool = False, border: str = "") -> void
  def progress_bar(self, x: int, y: int, w: int, pct: int, fg: str = BRIGHT_GREEN, bg: str = "", label: str = "") -> void
  def sparkline(self, x: int, y: int, w: int, values: list[int], fg: str = BRIGHT_CYAN, bg: str = "") -> void
  def tabs(self, x: int, y: int, w: int, labels: list[str], active: int = 0, fg: str = BRIGHT_WHITE, bg: str = BG_GRAY) -> void
  def text_input(self, x: int, y: int, w: int, value: str, cursor_pos: int = -1, focused: bool = False, placeholder: str = "") -> void
  def list_view(self, x: int, y: int, w: int, h: int, items: list[str], selected: int = 0, title: str = "", border_fg: str = CYAN, border: str = "rounded") -> void
  def table(self, x: int, y: int, w: int, h: int, headers: list[str], rows: list[list[str]], selected: int = -1, title: str = "", border_fg: str = CYAN, border: str = "rounded", col_widths: list[int] = []) -> void
  def log_view(self, x: int, y: int, w: int, h: int, lines: list[str], scroll: int = -1, title: str = "", border_fg: str = CYAN, border: str = "rounded") -> void
  def status_bar(self, y: int, left_text: str, right_text: str = "", fg: str = BRIGHT_WHITE, bg: str = BG_BLUE) -> void
  def render(self) -> void
  def render_to_string(self) -> str
  def wrap_text(self, x: int, y: int, w: int, h: int, text: str, fg: str = WHITE, bg: str = "", bold: bool = False) -> int
  def modal(self, w: int, h: int, title: str, lines: list[str], border_fg: str = BRIGHT_CYAN, bg: str = BG_BLACK, border: str = "rounded") -> Rect
  def close(self) -> void
  def __exit__(self) -> void
  def to_plain_text(self) -> str
def edit_line(text: str, cursor: int, ev: Event) -> tuple[str, int, bool]

class Session
  def __init__(self, mouse: bool = False, mouse_mode: int = 0)
  def close(self) -> void
  def __exit__(self) -> void
def session(mouse: bool = False, mouse_mode: int = 0) -> Session
def tabs_hit(x: int, y: int, w: int, labels: list[str], mx: int, my: int) -> int
def list_hit(x: int, y: int, w: int, h: int, item_count: int, selected: int, mx: int, my: int) -> int
def table_hit(x: int, y: int, w: int, h: int, row_count: int, selected: int, mx: int, my: int) -> int
def run_app(on_draw: (Screen) -> void, on_event: (Event) -> bool, fps: int = 30, mouse_mode: int = 1, title: str = "") -> void
```

## `std/ui`

```ruby
# NewPy Standard Library: ui (Pure-NewPy Desktop Controls, TreeView & Table on std/webview)

class Label
  win: webview.Window
  id: str
  def set_text(self, text: str) -> void

class Input
  win: webview.Window
  id: str
  def value(self) -> str
  def set_value(self, val: str) -> void

class Checkbox
  win: webview.Window
  id: str
  def is_checked(self) -> bool
  def set_checked(self, checked: bool) -> void

class Select
  win: webview.Window
  id: str
  def value(self) -> str
  def set_value(self, val: str) -> void

class Progress
  win: webview.Window
  id: str
  def set_value(self, pct: int) -> void

class Table
  win: webview.Window
  id: str
  columns: list[str]
  rows: list[list[str]]
  cb_name: str
  def set_rows(self, rows: list[list[str]]) -> void
  def add_row(self, row: list[str]) -> void
  def clear(self) -> void

class TreeNode
  id: str
  label: str
  children: list[TreeNode]
  expanded: bool
  def __init__(self, id: str, label: str, children: list[TreeNode] = [], expanded: bool = True)
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str

class TreeView
  win: webview.Window
  id: str
  cb_name: str
  def set_nodes(self, nodes: list[TreeNode]) -> void

class App
  win: webview.Window
  seq: int
  parts: list[str]
  theme: str
  def __init__(self, title: str, width: int = 960, height: int = 620, debug: bool = False)
  def set_theme(self, theme: str) -> void
  def set_title(self, title: str) -> void
  def set_size(self, width: int, height: int) -> void
  def set_min_size(self, width: int, height: int) -> void
  def center(self) -> void
  def set_dark_titlebar(self, dark: bool = True) -> void
  def set_fullscreen(self, enabled: bool = True) -> void
  def on_close_fn(self, cb: () -> bool) -> void
  def close(self) -> void
  def alert(self, title: str, message: str) -> void
  def confirm(self, title: str, message: str) -> bool
  def open_file_dialog(self, title: str = "Open File", filter: str = "All Files (*.*)|*.*") -> str?
  def save_file_dialog(self, title: str = "Save File", filter: str = "All Files (*.*)|*.*") -> str?
  def toast(self, message: str, duration_ms: int = 2500) -> void
  def post_fn(self, cb: () -> void) -> bool
  def set_interval_fn(self, ms: int, cb: () -> void) -> int
  def set_timeout_fn(self, ms: int, cb: () -> void) -> int
  def clear_timer(self, timer_id: int) -> void
  def eval_js_sync(self, js: str, timeout_ms: int = 5000) -> Result[json.Json, str]
  def capture_png(self, file_path: str, timeout_ms: int = 5000) -> Result[bool, str]
  def print_to_pdf(self, file_path: str, timeout_ms: int = 10000) -> Result[bool, str]
  def begin_row(self) -> void
  def end_row(self) -> void
  def begin_col(self, width_px: int = 0) -> void
  def end_col(self) -> void
  def heading(self, text: str) -> Label
  def label(self, text: str) -> Label
  def button(self, text: str, on_click: ptr) -> void
  def button_fn(self, text: str, on_click: () -> void) -> void
  def input(self, placeholder: str = "", value: str = "") -> Input
  def input_fn(self, on_change: (str) -> void, placeholder: str = "", value: str = "") -> Input
  def checkbox(self, text: str, checked: bool = False) -> Checkbox
  def checkbox_fn(self, text: str, on_change: (bool) -> void, checked: bool = False) -> Checkbox
  def select(self, options: list[str], selected: str = "") -> Select
  def select_fn(self, options: list[str], on_change: (str) -> void, selected: str = "") -> Select
  def progress(self, pct: int = 0) -> Progress
  def textarea(self, placeholder: str = "", value: str = "", rows: int = 3) -> Input
  def slider(self, min_val: int = 0, max_val: int = 100, value: int = 50, on_change: ptr? = None) -> Input
  def slider_fn(self, on_change: (str) -> void, min_val: int = 0, max_val: int = 100, value: int = 50) -> Input
  def badge(self, text: str) -> Label
  def divider(self) -> void
  def begin_card(self, title: str = "") -> void
  def end_card(self) -> void
  def table(self, columns: list[str], rows: list[list[str]], on_select: ptr? = None) -> Table
  def table_fn(self, columns: list[str], rows: list[list[str]], on_select: (int) -> void) -> Table
  def treeview(self, nodes: list[TreeNode], on_select: ptr? = None) -> TreeView
  def treeview_fn(self, nodes: list[TreeNode], on_select: (str) -> void) -> TreeView
  def run(self) -> void
  def __exit__(self) -> void
def try_app(title: str, width: int = 960, height: int = 620, debug: bool = False) -> Result[App, str]
```

## `std/url`

```ruby
# std/url - RFC 3986 URL parsing, normalization, resolution, query params, and encoding.
def encode_component(s: str) -> str
def decode_component(s: str) -> str
def try_decode_component(s: str) -> Result[str, str]
def encode_form(s: str) -> str
def decode_form(s: str) -> str
def try_decode_form(s: str) -> Result[str, str]
def encode_path(s: str) -> str
def remove_dot_segments(p: str) -> str

class QueryParams
  def __init__(self)
  def add(self, key: str, value: str) -> QueryParams
  def set(self, key: str, value: str) -> QueryParams
  def get(self, key: str) -> str?
  def get_or(self, key: str, default: str) -> str
  def get_all(self, key: str) -> list[str]
  def has(self, key: str) -> bool
  def remove(self, key: str) -> int
  def len(self) -> int
  def is_empty(self) -> bool
  def clear(self) -> QueryParams
  def keys(self) -> list[str]
  def pairs(self) -> list[tuple[str, str]]
  def to_dict(self) -> dict[str, str]
  def to_multi_dict(self) -> dict[str, list[str]]
  def sort(self) -> QueryParams
  def encode(self) -> str
  def __str__(self) -> str
def query_params() -> QueryParams
def parse_query(q: str) -> QueryParams
def query_from_dict(d: dict[str, str]) -> QueryParams

class Url
  scheme: str
  username: str
  password: str
  has_password: bool
  host: str
  port: int
  path: str
  query: str
  fragment: str
  has_authority: bool
  def __init__(self, scheme: str = "", username: str = "", password: str = "", has_password: bool = False, host: str = "", port: int = -1, path: str = "", query: str = "", fragment: str = "", has_authority: bool = False)
  def default_port(self) -> int
  def effective_port(self) -> int
  def is_absolute(self) -> bool
  def is_relative(self) -> bool
  def authority(self) -> str
  def host_port(self) -> str
  def origin(self) -> str
  def request_target(self) -> str
  def path_segments(self) -> list[str]
  def params(self) -> QueryParams
  def query_get(self, key: str) -> str?
  def query_get_all(self, key: str) -> list[str]
  def same_origin(self, other: Url) -> bool
  def normalize(self) -> Url
  def resolve(self, ref_str: str) -> Result[Url, str]
  def with_scheme(self, scheme: str) -> Url
  def with_host(self, host: str) -> Url
  def with_port(self, port: int) -> Url
  def with_path(self, path: str) -> Url
  def with_query(self, query: str) -> Url
  def with_params(self, qp: QueryParams) -> Url
  def with_fragment(self, fragment: str) -> Url
  def with_userinfo(self, username: str, password: str = "") -> Url
  def to_str(self) -> str
  def __str__(self) -> str
  def __eq__(self, other: Url) -> bool
def try_parse(raw: str) -> Result[Url, str]
def parse(raw: str) -> Url
def join(base: str, ref_str: str) -> str
def normalize_url(raw: str) -> str
def is_valid(raw: str) -> bool
def from_file_path(path: str) -> Url
def to_file_path(u: Url) -> Result[str, str]
```

## `std/webview`

```ruby
# NewPy Standard Library: webview (Native Edge WebView2 Desktop GUI + OS Dialogs)
def is_available() -> bool
def alert(title: str, message: str) -> void
def confirm(title: str, message: str) -> bool
def open_file_dialog(title: str = "Open File", filter: str = "All Files (*.*)|*.*") -> str?
def save_file_dialog(title: str = "Save File", filter: str = "All Files (*.*)|*.*") -> str?

class Reply
  def ok(self, value: str) -> void
  def ok_json(self, value: json.Json) -> void
  def err(self, message: str) -> void

class Window
  handle: ptr
  def __init__(self, title: str, width: int = 900, height: int = 600, resizable: bool = True, debug: bool = False, data_dir: str = "")
  def set_title(self, title: str) -> void
  def set_size(self, width: int, height: int) -> void
  def center(self) -> void
  def set_min_size(self, width: int, height: int) -> void
  def set_dark_titlebar(self, enabled: bool = True) -> void
  def set_fullscreen(self, enabled: bool = True) -> void
  def set_html(self, html: str) -> void
  def navigate(self, url: str) -> void
  def load_file(self, file_path: str) -> void
  def map_dir(self, host: str, dir_path: str) -> void
  def serve_bytes(self, url: str, data: bytes, content_type: str = "application/octet-stream", status: int = 200) -> void
  def serve_text(self, url: str, body: str, content_type: str = "text/html; charset=utf-8", status: int = 200) -> void
  def clear_served(self) -> void
  def print_to_pdf(self, file_path: str, timeout_ms: int = 10000) -> Result[bool, str]
  def url(self) -> str
  def document_title(self) -> str
  def reload(self) -> void
  def go_back(self) -> void
  def go_forward(self) -> void
  def stop(self) -> void
  def open_devtools(self) -> void
  def eval_js(self, js: str) -> void
  def eval_js_raw_async(self, js: str, cb: (str, bool) -> void) -> void
  def eval_js_async(self, js: str, cb: (json.Json) -> void) -> void
  def eval_js_sync(self, js: str, timeout_ms: int = 5000) -> Result[json.Json, str]
  def call_js(self, fn_expr: str, args: list[json.Json] = []) -> void
  def init_js(self, js: str) -> void
  def emit(self, event: str, data: str = "") -> void
  def emit_json(self, event: str, value: json.Json) -> void
  def bind(self, name: str, handler: ptr) -> void
  def bind_fn(self, name: str, handler: (str) -> str) -> void
  def bind_void_fn(self, name: str, handler: () -> void) -> void
  def bind_json_fn(self, name: str, handler: (json.Json) -> json.Json) -> void
  def bind_result_fn(self, name: str, handler: (str) -> Result[str, str]) -> void
  def bind_json_result_fn(self, name: str, handler: (json.Json) -> Result[json.Json, str]) -> void
  def bind_async_fn(self, name: str, handler: (str, Reply) -> void) -> void
  def bind_json_async_fn(self, name: str, handler: (json.Json, Reply) -> void) -> void
  def unbind(self, name: str) -> void
  def allow_origin(self, prefix: str) -> void
  def clear_allowed_origins(self) -> void
  def on_close_fn(self, handler: () -> bool) -> void
  def on_ready_fn(self, handler: () -> void) -> void
  def on_load_fn(self, handler: (str, bool) -> void) -> void
  def on_navigate_fn(self, handler: (str) -> bool) -> void
  def on_title_changed_fn(self, handler: (str) -> void) -> void
  def on_js_error_fn(self, handler: (str) -> void) -> void
  def on_new_window_fn(self, handler: (str) -> bool) -> void
  def set_background_color(self, r: int, g: int, b: int, a: int = 255) -> void
  def set_zoom(self, factor: float) -> void
  def capture_png(self, file_path: str, timeout_ms: int = 5000) -> Result[bool, str]
  def maximize(self) -> void
  def minimize(self) -> void
  def restore(self) -> void
  def focus(self) -> void
  def is_open(self) -> bool
  def set_always_on_top(self, enabled: bool = True) -> void
  def get_size(self) -> tuple[int, int]
  def query_text(self, selector: str, timeout_ms: int = 5000) -> Result[str?, str]
  def set_text(self, selector: str, text: str) -> void
  def query_value(self, selector: str, timeout_ms: int = 5000) -> Result[str?, str]
  def set_value(self, selector: str, value: str) -> void
  def set_html_at(self, selector: str, html: str) -> void
  def click(self, selector: str) -> void
  def add_css(self, css: str) -> void
  def wait_for_selector(self, selector: str, timeout_ms: int = 5000) -> Result[bool, str]
  def post_fn(self, cb: () -> void) -> bool
  def set_interval_fn(self, ms: int, cb: () -> void) -> int
  def set_timeout_fn(self, ms: int, cb: () -> void) -> int
  def clear_timer(self, timer_id: int) -> void
  def alert(self, title: str, message: str) -> void
  def confirm(self, title: str, message: str) -> bool
  def open_file_dialog(self, title: str = "Open File", filter: str = "All Files (*.*)|*.*") -> str?
  def save_file_dialog(self, title: str = "Save File", filter: str = "All Files (*.*)|*.*") -> str?
  def show(self) -> void
  def hide(self) -> void
  def poll(self) -> bool
  def close(self) -> void
  def run(self) -> void
  def __exit__(self) -> void
def try_new(title: str, width: int = 900, height: int = 600, resizable: bool = True, debug: bool = False, data_dir: str = "") -> Result[Window, str]
```

## `std/zip`

```ruby
# NewPy Standard Library: zip (Zero-Dependency Native PKZIP + RFC 1951 DEFLATE)
def crc32(data: bytes) -> int

class ZipInfo
  name: str
  size: int
  compressed_size: int
  method: int
  crc32: int
  def __init__(self, name: str, size: int, compressed_size: int, method: int, crc32: int)
  def is_dir(self) -> bool
  def __str__(self) -> str

class CompletedBytes
  returncode: int
  stdout: bytes
  stderr: bytes
  def ok(self) -> bool
  def check(self) -> CompletedBytes
  def __str__(self) -> str

class ZipWriter
  handle: ptr
  def __init__(self, zip_path: str)
  def add_bytes(self, arc_name: str, data: bytes, compress: bool = True) -> void
  def add_text(self, arc_name: str, text: str, compress: bool = True) -> void
  def add_file(self, disk_path: str, arc_name: str = "", compress: bool = True) -> void
  def add_dir(self, dir_path: str, prefix: str = "", compress: bool = True) -> void
  def close(self) -> void
  def __exit__(self) -> void

class ZipReader
  handle: ptr
  def __init__(self, zip_path: str)
  def count(self) -> int
  def names(self) -> list[str]
  def has(self, name: str) -> bool
  def info(self, name: str) -> ZipInfo
  def read_bytes(self, name: str) -> bytes
  def read_text(self, name: str) -> str
  def try_read_bytes(self, name: str) -> Result[bytes, str]
  def try_read_text(self, name: str) -> Result[str, str]
  def extract(self, name: str, dest_path: str) -> void
  def extract_all(self, dest_dir: str) -> void
  def close(self) -> void
  def __exit__(self) -> void
def create(zip_path: str) -> ZipWriter
def open(zip_path: str) -> ZipReader
def zip_dir(src_dir: str, out_zip: str, compress: bool = True) -> void
def unzip(zip_path: str, dest_dir: str) -> void
def list_names(zip_path: str) -> list[str]
def try_create(zip_path: str) -> Result[ZipWriter, str]
def try_open(zip_path: str) -> Result[ZipReader, str]
def try_zip_dir(src_dir: str, out_zip: str, compress: bool = True) -> Result[bool, str]
def try_unzip(zip_path: str, dest_dir: str) -> Result[bool, str]
```
