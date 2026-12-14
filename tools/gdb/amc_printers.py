"""GDB pretty-printers for the amc containers: the vectors (vector, SmallVector, FixedCapacityVector, inplace_vector),
the sets (FlatSet, SmallSet, their iterators and node handles), and the hash tables and their iterators.

Usage in GDB:
    source /path/to/amc/tools/gdb/amc_printers.py

Or from ~/.gdbinit:
    python
    import sys
    sys.path.insert(0, "/path/to/amc/tools/gdb")
    import amc_printers
    amc_printers.register_amc_printers(None)
    end
"""

import re
import gdb
import gdb.printing


# Matches amc::HashTable and amc::<inline_ns>::HashTable (without nested types).
_HASH_TABLE_PREFIX_RE = re.compile(r"^amc::(?:[A-Za-z_][A-Za-z0-9_]*::)?HashTable$")
_HASH_ITER_PREFIX_RE = re.compile(
    r"^amc::(?:[A-Za-z_][A-Za-z0-9_]*::)?hash_details::HashIterator$"
)
_VECTOR_PREFIX_RE = re.compile(r"^amc::(?:[A-Za-z_][A-Za-z0-9_]*::)?Vector$")
_FLAT_SET_PREFIX_RE = re.compile(r"^amc::(?:[A-Za-z_][A-Za-z0-9_]*::)?FlatSet$")
_SMALL_SET_PREFIX_RE = re.compile(r"^amc::(?:[A-Za-z_][A-Za-z0-9_]*::)?SmallSet$")
_SMALL_SET_ITER_PREFIX_RE = re.compile(
    r"^amc::(?:[A-Za-z_][A-Za-z0-9_]*::)?SmallSetIterator$"
)
_NODE_HANDLE_PREFIX_RE = re.compile(
    r"^amc::(?:[A-Za-z_][A-Za-z0-9_]*::)?set_details::NodeHandle$"
)
_MAP_NODE_HANDLE_PREFIX_RE = re.compile(
    r"^amc::(?:[A-Za-z_][A-Za-z0-9_]*::)?hash_details::MapNodeHandle$"
)

# Constants from include/amc/hashtable.hpp.
_GROUP_BYTES = 16
_GROUP_LANES = 12
_ALIVE_BYTE = 1
_END_BYTE = 2
_CHUNK_GROUPS = 256
_CHUNK_ALIVE_BYTES = 4096


def _template_prefix(typename):
    """Return the template name before '<' for a top-level template instantiation, or None."""
    if not typename or not typename.endswith(">"):
        return None
    lt = typename.find("<")
    if lt < 0:
        return None
    depth = 0
    for idx in range(lt, len(typename)):
        ch = typename[idx]
        if ch == "<":
            depth += 1
        elif ch == ">":
            depth -= 1
            if depth == 0:
                return typename[:lt] if idx == len(typename) - 1 else None
    return None


def _has_field(gdb_type, name):
    """Return True if a struct/union gdb.Type has a direct field with the given name."""
    for field in gdb_type.fields():
        if field.name == name:
            return True
    return False


def _type_prefix(gdb_type):
    """Template name of a struct gdb.Type (see _template_prefix), or None."""
    base_type = gdb_type.strip_typedefs().unqualified()
    return _template_prefix(base_type.tag or base_type.name)


def _find_base(val, prefix_re):
    """The base class subobject of 'val', at any depth, whose template name matches 'prefix_re', with the match."""
    for field in val.type.strip_typedefs().fields():
        if not field.is_base_class:
            continue
        base = val[field]
        match = prefix_re.match(_type_prefix(base.type) or "")
        if match:
            return base, match
        found = _find_base(base, prefix_re)
        if found is not None:
            return found
    return None


def _noun(count):
    return "element" if count == 1 else "elements"


# Storage base classes of amc::Vector (include/amc/vectorcommon.hpp).
_VECTOR_BASE_RE = re.compile(
    r"^amc::(?:[A-Za-z_][A-Za-z0-9_]*::)?vec::(Std|Small|Static)VectorBase$"
)


class _VectorState:
    """Size, capacity and first element of an amc::Vector, read from its storage base class:
    - StdVectorBase (amc::vector): _size, _capa and the pointer _storage;
    - SmallVectorBase (SmallVector): in the inline state, which has no flag, the capacity member holds the size and the
      size member the inline capacity plus one, larger than the size (_capa < _size), and the elements start at
      _storage. Otherwise, the first bytes of _storage hold the pointer to the dynamic storage;
    - StaticVectorBase (FixedCapacityVector, inplace_vector): _size, _capa and the elements from _firstEl.
    The elements after the first one of the inline storages are in a derived class (VectorWithInplaceStorage)."""

    def __init__(self, val):
        self.kind = None
        found = _find_base(val, _VECTOR_BASE_RE)
        if found is None:
            return
        base, match = found
        self.kind = match.group(1)
        elem_ptr_type = val.type.strip_typedefs().unqualified().template_argument(0).pointer()
        size = int(base["_size"])
        capa = int(base["_capa"])
        self.inline = self.kind == "Static"
        if self.kind == "Static":
            self.data = base["_firstEl"].address.cast(elem_ptr_type)
        elif self.kind == "Std":
            self.data = base["_storage"]
        elif capa < size:
            self.inline = True
            size, capa = capa, size - 1
            self.data = base["_storage"].address.cast(elem_ptr_type)
        else:
            self.data = base["_storage"].address.cast(elem_ptr_type.pointer()).dereference()
        self.size = max(size, 0)
        self.capacity = capa

    def elements(self):
        for idx in range(self.size):
            yield (self.data + idx).dereference()


def _std_vector_size(val):
    """Size of a std::vector of libstdc++ or libc++, or None."""
    for first, last in ((("_M_impl", "_M_start"), ("_M_impl", "_M_finish")), (("__begin_",), ("__end_",))):
        try:
            return int(_field_path(val, last) - _field_path(val, first))
        except gdb.error:
            continue
    return None


def _std_set_size(val):
    """Size of a std::set of libstdc++ or libc++, or None."""
    for path in (("_M_t", "_M_impl", "_M_node_count"), ("__tree_", "__size_"), ("__tree_", "__pair3_", "__value_")):
        try:
            return int(_field_path(val, path))
        except gdb.error:
            continue
    return None


def _field_path(val, path):
    """The member of 'val' at 'path', a sequence of names (looked up in the base classes too). Raises gdb.error."""
    for name in path:
        val = val[name]
    return val


def _visualized_children(val):
    """The values of the children of 'val' given by its pretty-printer (libstdc++'s std::set for instance), or None
    without one."""
    visualizer = gdb.default_visualizer(val)
    if visualizer is None or not hasattr(visualizer, "children"):
        return None
    return (child for _, child in visualizer.children())


class _ContainerElements:
    """Size (None if unknown) and elements of a container held by an amc set: an amc vector or set, read by the
    printers of this file, otherwise a std::vector (read here) or another container, read by its pretty-printer."""

    def __init__(self, val):
        self._val = val
        self._kind = None
        self.size = None
        prefix = _type_prefix(val.type)
        if prefix is not None and _VECTOR_PREFIX_RE.match(prefix):
            self._vector = _VectorState(val)
            if self._vector.kind is not None:
                self._kind = "amc_vector"
                self.size = self._vector.size
        elif prefix is not None and _FLAT_SET_PREFIX_RE.match(prefix):
            self._kind = "amc_set"
            self._inner = _ContainerElements(val["_sortedVector"])
            self.size = self._inner.size
        elif prefix in ("std::vector", "std::__1::vector", "std::__debug::vector"):
            self.size = _std_vector_size(val)
            if self.size is not None:
                self._kind = "std_vector"
        else:
            self.size = _std_set_size(val)

    def elements(self):
        if self._kind == "amc_vector":
            yield from self._vector.elements()
        elif self._kind == "amc_set":
            yield from self._inner.elements()
        elif self._kind == "std_vector":
            try:
                data = _field_path(self._val, ("_M_impl", "_M_start"))
            except gdb.error:
                data = self._val["__begin_"]
            for idx in range(self.size):
                yield (data + idx).dereference()
        else:
            children = _visualized_children(self._val)
            if children is None:
                yield self._val  # no pretty-printer: the container as is
            else:
                yield from children

    def empty(self):
        if self.size is not None:
            return self.size == 0
        for _ in self.elements():
            return False
        return True


def _element_from_slot(slot, elem_field=None):
    """Extract the user value (std::pair<const Key, T> or Key) from a hash_details::Slot."""
    storage = slot["e"]
    if elem_field is None:
        elem_field = "val" if _has_field(storage.type, "val") else "mut"
    return storage[elem_field], elem_field


class HashTablePrinter:
    """Pretty-printer for amc::HashTable (HashMap, HashSet, FlatHashMap, FlatHashSet,
    SmallHashMap, SmallHashSet)."""

    def __init__(self, val):
        self._val = val
        base_type = val.type.strip_typedefs().unqualified()
        self._is_map = base_type.template_argument(1).code != gdb.TYPE_CODE_VOID
        self._inline_cap = int(base_type.template_argument(6))
        self._flat = bool(int(base_type.template_argument(7)))
        self._size = int(val["_size"])

    def _container_name(self):
        if self._flat:
            return "amc::FlatHashMap" if self._is_map else "amc::FlatHashSet"
        if self._inline_cap > 0:
            return "amc::SmallHashMap" if self._is_map else "amc::SmallHashSet"
        return "amc::HashMap" if self._is_map else "amc::HashSet"

    def to_string(self):
        noun = "element" if self._size == 1 else "elements"
        return f"{self._container_name()} with {self._size} {noun}"

    def display_hint(self):
        return "map" if self._is_map else "array"

    def _iter_flat_slots(self, inferior):
        heap = self._val["_h"]
        p_slots = heap["pSlots"]
        p_groups = self._val["_pGroups"]
        if int(p_slots) == 0 or int(p_groups) == 0:
            return

        nb_groups = int(heap["mask"]) + 1
        groups_addr = int(p_groups)
        yielded = 0

        for g_start in range(0, nb_groups, _CHUNK_GROUPS):
            count = min(_CHUNK_GROUPS, nb_groups - g_start)
            raw = bytes(
                inferior.read_memory(
                    groups_addr + g_start * _GROUP_BYTES, count * _GROUP_BYTES
                )
            )
            for offset in range(count):
                base = offset * _GROUP_BYTES
                slot_base = (g_start + offset) * _GROUP_LANES
                for lane in range(_GROUP_LANES):
                    if raw[base + lane] != 0:
                        yield (p_slots + slot_base + lane).dereference()
                        yielded += 1
                        if yielded >= self._size:
                            return

    def _iter_inline_slots(self, inferior, slot_ptr_type):
        inline = self._val["_in"]
        end_pos = min(int(self._val["_end"]), self._inline_cap)
        if end_pos == 0:
            return
        slots_addr = inline["slots"].address
        alive_addr = inline["alive"].address
        if slots_addr is None or alive_addr is None:
            return

        p_slots = slots_addr.cast(slot_ptr_type)
        alive = bytes(inferior.read_memory(int(alive_addr), end_pos))
        yielded = 0

        for pos in range(end_pos):
            state = alive[pos]
            if state == _END_BYTE:
                return
            if state == _ALIVE_BYTE:
                yield (p_slots + pos).dereference()
                yielded += 1
                if yielded >= self._size:
                    return

    def _iter_dense_heap_slots(self, inferior, slot_type):
        heap = self._val["_h"]
        p_slots = heap["pSlots"]
        if int(p_slots) == 0:
            return

        cap = int(heap["cap"])
        first = int(heap["first"])
        end_pos = int(self._val["_end"])
        if first >= end_pos or end_pos > cap:
            return

        # Matches HashTable::AliveOf: align (pSlots + cap) up to 8 bytes.
        alive_base = int(p_slots) + cap * slot_type.sizeof
        alive_addr = (alive_base + 7) & ~7
        yielded = 0

        for pos_start in range(first, end_pos, _CHUNK_ALIVE_BYTES):
            count = min(_CHUNK_ALIVE_BYTES, end_pos - pos_start)
            alive = bytes(inferior.read_memory(alive_addr + pos_start, count))
            for offset in range(count):
                state = alive[offset]
                if state == _END_BYTE:
                    return
                if state == _ALIVE_BYTE:
                    yield (p_slots + pos_start + offset).dereference()
                    yielded += 1
                    if yielded >= self._size:
                        return

    def _iter_slots(self):
        if self._size == 0:
            return

        inferior = gdb.selected_inferior()
        slot_ptr_type = self._val["_h"]["pSlots"].type

        if self._flat:
            yield from self._iter_flat_slots(inferior)
        elif self._inline_cap > 0 and int(self._val["_pGroups"]) == 0:
            yield from self._iter_inline_slots(inferior, slot_ptr_type)
        else:
            yield from self._iter_dense_heap_slots(inferior, slot_ptr_type.target())

    def children(self):
        try:
            idx = 0
            elem_field = None
            for slot in self._iter_slots():
                elem, elem_field = _element_from_slot(slot, elem_field)
                if self._is_map:
                    yield (f"[{idx}]", elem["first"])
                    idx += 1
                    yield (f"[{idx}]", elem["second"])
                    idx += 1
                else:
                    yield (f"[{idx}]", elem)
                    idx += 1
        except gdb.MemoryError:
            return


class HashIteratorPrinter:
    """Pretty-printer for amc::hash_details::HashIterator<SlotT, Value, kFlat, IsConst>."""

    def __init__(self, val):
        self._val = val
        it_type = val.type.strip_typedefs().unqualified()
        # hash_details::Slot<Key, T, Link, kHashed>: a map if T is not void (the slots of the maps whose
        # std::pair<Key, T> is not standard layout have no 'val' member, like the ones of the sets)
        slot_type = it_type.template_argument(0).strip_typedefs()
        self._is_map = slot_type.template_argument(1).code != gdb.TYPE_CODE_VOID

    def _is_end(self):
        """end() has a null slot, and so has an iterator incremented past the last element: at the end byte of the
        dense storage, or at the sentinel group of the flat storage, whose byte (1) is never a fingerprint there."""
        return int(self._val["_pSlot"]) == 0

    def to_string(self):
        if self._is_end():
            return "amc::HashIterator (end)"
        return "amc::HashIterator"

    def children(self):
        if self._is_end():
            return
        try:
            elem, _ = _element_from_slot(self._val["_pSlot"].dereference())
            if self._is_map:
                yield ("first", elem["first"])
                yield ("second", elem["second"])
            else:
                yield ("value", elem)
        except gdb.MemoryError:
            return


class VectorPrinter:
    """Pretty-printer for amc::Vector (vector, SmallVector, FixedCapacityVector, inplace_vector)."""

    def __init__(self, val):
        self._val = val
        self._state = _VectorState(val)

    def _container_name(self):
        kind = self._state.kind
        if kind == "Std":
            return "amc::vector"
        if kind == "Small":
            return "amc::SmallVector"
        # inplace_vector is a FixedCapacityVector of BadAllocGrowingPolicy and std::size_t
        vec_type = self._val.type.strip_typedefs().unqualified()
        policy = vec_type.template_argument(3).strip_typedefs()
        size_type = vec_type.template_argument(2).strip_typedefs()
        if (policy.tag or policy.name or "").endswith("BadAllocGrowingPolicy") and size_type.sizeof == gdb.lookup_type(
            "void"
        ).pointer().sizeof:
            return "amc::inplace_vector"
        return "amc::FixedCapacityVector"

    def to_string(self):
        state = self._state
        if state.kind is None:
            return "amc::Vector"
        text = f"{self._container_name()} with {state.size} {_noun(state.size)}, capacity {state.capacity}"
        if state.kind == "Small" and state.inline:
            text += ", inline"
        return text

    def display_hint(self):
        return "array"

    def children(self):
        if self._state.kind is None:
            return
        try:
            for idx, elem in enumerate(self._state.elements()):
                yield (f"[{idx}]", elem)
        except gdb.MemoryError:
            return


class FlatSetPrinter:
    """Pretty-printer for amc::FlatSet: the elements of its sorted vector (an amc vector, a std::vector, or another
    vector type read by its own pretty-printer)."""

    def __init__(self, val):
        self._elems = _ContainerElements(val["_sortedVector"])

    def to_string(self):
        size = self._elems.size
        if size is None:
            return "amc::FlatSet"
        return f"amc::FlatSet with {size} {_noun(size)}"

    def display_hint(self):
        return "array"

    def children(self):
        try:
            for idx, elem in enumerate(self._elems.elements()):
                yield (f"[{idx}]", elem)
        except gdb.MemoryError:
            return


class SmallSetPrinter:
    """Pretty-printer for amc::SmallSet: while its set (_set) is empty, the elements of its inline vector (_vec), in
    insertion order, otherwise the elements of the set (a std::set, a FlatSet...), the vector being then empty."""

    def __init__(self, val):
        self._vec = _VectorState(val["_vec"])
        self._set = _ContainerElements(val["_set"])
        self._inline = self._set.empty()

    def to_string(self):
        if self._inline:
            return f"amc::SmallSet with {self._vec.size} {_noun(self._vec.size)}, inline"
        size = self._set.size
        if size is None:
            return "amc::SmallSet"
        return f"amc::SmallSet with {size} {_noun(size)}"

    def display_hint(self):
        return "array"

    def children(self):
        elems = self._vec.elements() if self._inline else self._set.elements()
        try:
            for idx, elem in enumerate(elems):
                yield (f"[{idx}]", elem)
        except gdb.MemoryError:
            return


def _variant_index_and_address(variant):
    """Index of the alternative of a std::variant of libstdc++ or libc++ and the address of its storage (shared by its
    alternatives), or (None, None)."""
    for index_path, storage_path in ((("_M_index",), ("_M_u",)), (("__impl_", "__index"), ("__impl_", "__data"))):
        try:
            return int(_field_path(variant, index_path)), _field_path(variant, storage_path).address
        except gdb.error:
            continue
    return None, None


class SmallSetIteratorPrinter:
    """Pretty-printer for amc::SmallSetIterator<T, SetIt>, the iterator of a SmallSet whose set iterator is not a
    pointer: a std::variant of an iterator of the set (index 0) and of a pointer to an element of the inline vector
    (index 1). The element of an iterator of the set is printed by the pretty-printer of this iterator, if any."""

    def __init__(self, val):
        it_type = val.type.strip_typedefs().unqualified()
        self._index, address = _variant_index_and_address(val["_iter"])
        self._iterator = None
        if self._index == 0:
            self._iterator = address.cast(it_type.template_argument(1).pointer()).dereference()
        elif self._index == 1:
            elem_ptr_type = it_type.template_argument(0).const().pointer()
            pointer = address.cast(elem_ptr_type.pointer()).dereference()
            if int(pointer) != 0:
                self._iterator = pointer.dereference()

    def to_string(self):
        if self._index == 1:
            return "amc::SmallSetIterator (inline)" if self._iterator is not None else "amc::SmallSetIterator (null)"
        return "amc::SmallSetIterator"

    def children(self):
        if self._iterator is not None:
            yield ("value", self._iterator)


class NodeHandlePrinter:
    """Pretty-printer for amc::set_details::NodeHandle (the node_type of FlatSet, SmallSet, HashSet, FlatHashSet and
    SmallHashSet) and amc::hash_details::MapNodeHandle (the one of the hash maps): their element, alive if and only if
    the std::optional of their allocator is engaged."""

    def __init__(self, val):
        self._val = val
        self._is_map = _MAP_NODE_HANDLE_PREFIX_RE.match(_type_prefix(val.type) or "") is not None
        self._name = "amc::MapNodeHandle" if self._is_map else "amc::NodeHandle"

    def _engaged(self):
        alloc = self._val["_alloc"]
        for path in (("_M_payload", "_M_engaged"), ("__engaged_",)):
            try:
                return bool(int(_field_path(alloc, path)))
            except gdb.error:
                continue
        children = _visualized_children(alloc)
        if children is None:
            return True  # unknown std::optional: the element is printed
        for _ in children:
            return True
        return False

    def to_string(self):
        return self._name if self._engaged() else f"{self._name} (empty)"

    def children(self):
        if not self._engaged():
            return
        storage = self._val["_s"]
        if self._is_map:
            pair = storage["kv"]
            yield ("key", pair["first"])
            yield ("mapped", pair["second"])
        else:
            yield ("value", storage["v"])


class _AmcSubprinter(gdb.printing.SubPrettyPrinter):
    def __init__(self, name, prefix_re, printer_cls):
        super().__init__(name)
        self._prefix_re = prefix_re
        self._printer_cls = printer_cls

    def match(self, prefix):
        return self.enabled and self._prefix_re.match(prefix) is not None

    def instantiate(self, val):
        return self._printer_cls(val)


class AmcPrettyPrinter(gdb.printing.PrettyPrinter):
    """Collection of GDB pretty-printers for amc containers."""

    def __init__(self):
        super().__init__("amc", [])
        self.subprinters = [
            _AmcSubprinter("HashTable", _HASH_TABLE_PREFIX_RE, HashTablePrinter),
            _AmcSubprinter("HashIterator", _HASH_ITER_PREFIX_RE, HashIteratorPrinter),
            _AmcSubprinter("Vector", _VECTOR_PREFIX_RE, VectorPrinter),
            _AmcSubprinter("FlatSet", _FLAT_SET_PREFIX_RE, FlatSetPrinter),
            _AmcSubprinter("SmallSet", _SMALL_SET_PREFIX_RE, SmallSetPrinter),
            _AmcSubprinter("SmallSetIterator", _SMALL_SET_ITER_PREFIX_RE, SmallSetIteratorPrinter),
            _AmcSubprinter("NodeHandle", _NODE_HANDLE_PREFIX_RE, NodeHandlePrinter),
            _AmcSubprinter("MapNodeHandle", _MAP_NODE_HANDLE_PREFIX_RE, NodeHandlePrinter),
        ]

    def __call__(self, val):
        base_type = val.type.strip_typedefs().unqualified()
        if base_type.code != gdb.TYPE_CODE_STRUCT:
            return None
        typename = base_type.tag or base_type.name
        prefix = _template_prefix(typename)
        if prefix is None:
            return None
        for subprinter in self.subprinters:
            if subprinter.match(prefix):
                return subprinter.instantiate(val)
        return None


def build_pretty_printer():
    return AmcPrettyPrinter()


def register_amc_printers(objfile=None):
    gdb.printing.register_pretty_printer(
        objfile, build_pretty_printer(), replace=True
    )


register_amc_printers(gdb.current_objfile())
