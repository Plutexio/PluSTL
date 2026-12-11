import re

import gdb
import gdb.printing


SCALAR_TYPE_CODES = (
    gdb.TYPE_CODE_PTR,
    gdb.TYPE_CODE_INT,
    gdb.TYPE_CODE_BOOL,
    gdb.TYPE_CODE_CHAR,
    gdb.TYPE_CODE_ENUM,
    gdb.TYPE_CODE_FLT,
)


def _instance_fields(type_):
    return [field for field in type_.fields() if hasattr(field, 'bitpos')]


def _atomic_load(val):
    current = val
    while current.type.strip_typedefs().code not in SCALAR_TYPE_CODES:
        fields = _instance_fields(current.type.strip_typedefs())
        if not fields:
            raise gdb.error(f"cannot read the value of {val.type}")
        current = current[fields[0]]
    return current


def _atomic_int(val):
    try:
        return int(_atomic_load(val))
    except gdb.error:
        return -1


def _split_template_arguments(type_name):
    start = type_name.find('<')
    if start < 0:
        return []
    arguments = []
    depth = 0
    current = ''
    for char in type_name[start + 1:]:
        if char in '<([':
            depth += 1
        elif char in '>)]':
            if depth == 0:
                break
            depth -= 1
        elif char == ',' and depth == 0:
            arguments.append(current.strip())
            current = ''
            continue
        current += char
    arguments.append(current.strip())
    return arguments


def _template_int(type_, index):
    basic_type = type_.strip_typedefs()
    try:
        return int(basic_type.template_argument(index))
    except (gdb.error, RuntimeError, TypeError, ValueError):
        argument = _split_template_arguments(str(basic_type))[index]
        return int(re.sub(r'[uUlL]+$', '', argument), 0)


def _field_through_bases(val, name):
    try:
        return val[name]
    except gdb.error:
        for field in val.type.strip_typedefs().fields():
            if field.is_base_class:
                try:
                    return _field_through_bases(val.cast(field.type), name)
                except gdb.error:
                    continue
        raise


def _symbol_at(address):
    try:
        description = gdb.execute(f'info symbol {address}', to_string=True)
    except gdb.error:
        return None
    if description.startswith('No symbol'):
        return None
    return re.sub(r'(\s+\+\s+\d+)?\s+in section\s+\S+.*$', '', description.strip(), flags=re.S)


STRING_METADATA_SUFFIX = re.compile(r'\s+\[len=\d+, cap=\d+(, \w+)?\]$')


def _key_label(key):
    visualizer = gdb.default_visualizer(key)
    if visualizer is None:
        return f'[{key}]'
    text = visualizer.to_string()
    if isinstance(text, gdb.Value):
        return _key_label(text)
    if text is None:
        return f'[{key}]'
    return f'[{STRING_METADATA_SUFFIX.sub("", str(text))}]'


def _template_body_after(text, marker):
    start = text.rfind(marker)
    if start < 0:
        return None
    position = start + len(marker)
    depth = 0
    for end in range(position, len(text)):
        if text[end] == '<':
            depth += 1
        elif text[end] == '>':
            if depth == 0:
                return text[position:end]
            depth -= 1
    return None


class DynamicArrayPrinter:
    def __init__(self, val):
        self.val = val

    def to_string(self):
        return f"DynamicArray [size={int(self.val['mSize'])}, cap={int(self.val['mCapacity'])}]"

    def children(self):
        data = self.val['mData']
        if int(data) == 0:
            return
        for index in range(int(self.val['mSize'])):
            yield f'[{index}]', data[index]

    def display_hint(self):
        return 'array'


class StaticArrayPrinter:
    def __init__(self, val):
        self.val = val

    def _element_count(self):
        low, high = self.val['mData'].type.strip_typedefs().range()
        return high - low + 1

    def to_string(self):
        return f"StaticArray [size={self._element_count()}]"

    def children(self):
        data = self.val['mData']
        for index in range(self._element_count()):
            yield f'[{index}]', data[index]

    def display_hint(self):
        return 'array'


class QueuePrinter:
    def __init__(self, val, label="Queue"):
        self.val = val
        self.label = label

    def to_string(self):
        size = int(self.val['mSize'])
        capacity = int(self.val['mCapacity'])
        head = int(self.val['mHead'])
        return f"{self.label} [size={size}, cap={capacity}, head={head}]"

    def children(self):
        data = self.val['mData']
        capacity = int(self.val['mCapacity'])
        if int(data) == 0 or capacity == 0:
            return
        head = int(self.val['mHead'])
        for index in range(int(self.val['mSize'])):
            yield f'[{index}]', data[(head + index) % capacity]

    def display_hint(self):
        return 'array'


def _hashmap_value_pointer_type(hash_map):
    basic_type = hash_map.type.strip_typedefs()
    candidates = (
        lambda: basic_type.template_argument(3).template_argument(0),
        lambda: gdb.lookup_type(f'{basic_type}::ValueType'),
        lambda: gdb.lookup_type(
            f'std::pair<{basic_type.template_argument(0)}, {basic_type.template_argument(1)}>'),
    )
    for candidate in candidates:
        try:
            value_type = candidate().strip_typedefs()
            if any(field.name == 'first' for field in value_type.fields()):
                return value_type.pointer()
        except (gdb.error, RuntimeError):
            continue
    raise gdb.error(f"cannot find the std::pair type stored by {basic_type}")


class HashMapPrinter:
    def __init__(self, val):
        self.val = val

    def to_string(self):
        count = int(self.val['mElementCount'])
        buckets = int(self.val['mBucketCount'])
        return f"HashMap [elements={count}, buckets={buckets}]"

    def children(self):
        buckets = self.val['mBuckets']
        if int(buckets) == 0:
            return
        pair_pointer_type = _hashmap_value_pointer_type(self.val)
        for bucket in range(int(self.val['mBucketCount'])):
            node = buckets[bucket]
            while int(node) != 0:
                pair = node['Storage'].address.cast(pair_pointer_type).dereference()
                yield _key_label(pair['first']), pair['second']
                node = node['Next']


class HashSetPrinter:
    OCCUPIED = 1

    def __init__(self, val):
        self.val = val

    def to_string(self):
        size = int(self.val['mSize'])
        capacity = int(self.val['mCapacity'])
        deleted = int(self.val['mDeletedCount'])
        return f"HashSet [size={size}, cap={capacity}, deleted={deleted}]"

    def children(self):
        slots = self.val['mSlots']
        if int(slots) == 0:
            return
        element_pointer_type = self.val.type.strip_typedefs().template_argument(0).pointer()
        index = 0
        for slot_index in range(int(self.val['mCapacity'])):
            slot = slots[slot_index]
            if int(slot['State']) == self.OCCUPIED:
                yield f'[{index}]', slot['Storage'].address.cast(element_pointer_type).dereference()
                index += 1

    def display_hint(self):
        return 'array'


class BasicPathPrinter:
    def __init__(self, val):
        self.val = val

    def to_string(self):
        return self.val['mPath']


class MoveOnlyFunctionPrinter:
    def __init__(self, val):
        self.val = val

    def _signature(self):
        arguments = _split_template_arguments(str(self.val.type.strip_typedefs()))
        return arguments[0] if arguments else '?'

    def to_string(self):
        vtable = self.val['mVTable']
        label = f"MoveOnlyFunction<{self._signature()}>"
        if int(vtable) == 0:
            return f"{label} = empty"
        symbol = _symbol_at(int(vtable))
        callable_name = _template_body_after(symbol, '::VTableFor<') if symbol else None
        return f"{label} -> {callable_name or f'vtable @ {hex(int(vtable))}'}"


class _ControlPointerPrinter:
    KIND = "TPointer"

    def __init__(self, val):
        self.val = val

    def _live_pointee_address(self):
        control = self.val['control']
        if int(control) == 0:
            return None
        return control.dereference()['ptr']

    def to_string(self):
        control = self.val['control']
        if int(control) == 0:
            return f"{self.KIND} = nullptr"

        block = control.dereference()
        pointee = block['ptr']
        strong = _atomic_int(block['strongCount'])
        weak = _atomic_int(block['weakCount'])
        uses = (weak - 1) if strong > 0 else weak

        if int(pointee) == 0:
            return f"{self.KIND} <expired> [strong={strong}, uses={uses}]"
        return f"{self.KIND} @ {pointee} [strong={strong}, uses={uses}]"

    def children(self):
        pointee = self._live_pointee_address()
        if pointee is None or int(pointee) == 0:
            return
        element_type = self.val.type.strip_typedefs().template_argument(0)
        yield 'pointee', pointee.cast(element_type.pointer()).dereference()


class TOwningPointerPrinter(_ControlPointerPrinter):
    KIND = "TOwningPointer"


class TUsePointerPrinter(_ControlPointerPrinter):
    KIND = "TUsePointer"


class ConcurrentArrayPrinter:
    def __init__(self, val):
        self.val = val

    def _chunk_size(self):
        return _template_int(self.val.type, 1)

    def to_string(self):
        committed = _atomic_int(self.val['mCommitted'])
        reserved = _atomic_int(self.val['mReserved'])
        chunks = _atomic_int(self.val['mAllocatedChunks'])
        text = f"ConcurrentArray [size={committed}, cap={chunks * self._chunk_size()}, chunks={chunks}"
        if reserved != committed:
            text += f", in-flight={reserved - committed}"
        return text + "]"

    def children(self):
        chunk_size = self._chunk_size()
        chunk_table = self.val['mChunks']
        for index in range(_atomic_int(self.val['mCommitted'])):
            chunk = _atomic_load(chunk_table[index // chunk_size])
            if int(chunk) == 0:
                return
            yield f'[{index}]', chunk[index % chunk_size]

    def display_hint(self):
        return 'array'


class ConcurrentQueuePrinter:
    def __init__(self, val):
        self.val = val
        self.buffer = QueuePrinter(val['mBuffer'], label="ConcurrentQueue")

    def to_string(self):
        return self.buffer.to_string()

    def children(self):
        return self.buffer.children()

    def display_hint(self):
        return 'array'


class ConcurrentRingQueuePrinter:
    def __init__(self, val):
        self.val = val

    def _slot_count(self):
        low, high = self.val['mSlots'].type.strip_typedefs().range()
        return high - low + 1

    def _head_and_size(self):
        slot_count = self._slot_count()
        head = _atomic_int(self.val['mHead'])
        tail = _atomic_int(self.val['mTail'])
        return head, (tail - head) & (slot_count - 1)

    def to_string(self):
        head, size = self._head_and_size()
        return f"ConcurrentRingQueue [size={size}, cap={self._slot_count() - 1}, head={head}]"

    def children(self):
        slot_count = self._slot_count()
        slots = self.val['mSlots']
        head, size = self._head_and_size()
        for index in range(size):
            yield f'[{index}]', slots[(head + index) & (slot_count - 1)]

    def display_hint(self):
        return 'array'


class _StripedHashTablePrinter:
    KIND = "StripedHashTable"

    def __init__(self, val):
        self.val = val

    def _field(self, name):
        return _field_through_bases(self.val, name)

    def _locked_stripe_count(self):
        stripes = self._field('mStripes')['mStripes']
        low, high = stripes.type.strip_typedefs().range()
        return sum(1 for index in range(low, high + 1)
                   if _atomic_int(stripes[index]['Lock']['mFlag']) == 1)

    def to_string(self):
        size = _atomic_int(self._field('mSize'))
        buckets = _atomic_int(self._field('mBucketCount'))
        text = f"{self.KIND} [size={size}, buckets={buckets}"
        locked = self._locked_stripe_count()
        if locked:
            text += f", locked-stripes={locked}"
        return text + "]"

    def _entries(self):
        buckets = self._field('mBuckets')
        if int(buckets) == 0:
            return
        for bucket in range(_atomic_int(self._field('mBucketCount'))):
            node = buckets[bucket]
            while int(node) != 0:
                entry = node['Entry']
                yield entry.cast(entry.type.strip_typedefs())
                node = node['Next']


class ConcurrentHashMapPrinter(_StripedHashTablePrinter):
    KIND = "ConcurrentHashMap"

    def children(self):
        for entry in self._entries():
            yield _key_label(entry['Key']), entry['Value']


class ConcurrentHashSetPrinter(_StripedHashTablePrinter):
    KIND = "ConcurrentHashSet"

    def children(self):
        for index, entry in enumerate(self._entries()):
            yield f'[{index}]', entry

    def display_hint(self):
        return 'array'


class ConcurrentStringPrinter:
    def __init__(self, val):
        self.val = val

    def to_string(self):
        return _field_through_bases(self.val, 'mValue')


def build_pretty_printer():
    printer = gdb.printing.RegexpCollectionPrettyPrinter("PluSTL")
    printer.add_printer('DynamicArray', '^Plu::DynamicArray<.*>$', DynamicArrayPrinter)
    printer.add_printer('StaticArray', '^Plu::StaticArray<.*>$', StaticArrayPrinter)
    printer.add_printer('Queue', '^Plu::Queue<.*>$', QueuePrinter)
    printer.add_printer('HashMap', '^Plu::HashMap<.*>$', HashMapPrinter)
    printer.add_printer('HashSet', '^Plu::HashSet<.*>$', HashSetPrinter)
    printer.add_printer('BasicPath', '^Plu::BasicPath<.*>$', BasicPathPrinter)
    printer.add_printer('MoveOnlyFunction', '^Plu::MoveOnlyFunction<.*>$', MoveOnlyFunctionPrinter)
    printer.add_printer('TOwningPointer', '^Plu::TOwningPointer<.*>$', TOwningPointerPrinter)
    printer.add_printer('TUsePointer', '^Plu::TUsePointer<.*>$', TUsePointerPrinter)
    printer.add_printer('ConcurrentArray', '^Plu::ConcurrentArray<.*>$', ConcurrentArrayPrinter)
    printer.add_printer('ConcurrentQueue', '^Plu::ConcurrentQueue<.*>$', ConcurrentQueuePrinter)
    printer.add_printer('ConcurrentRingQueue', '^Plu::ConcurrentRingQueue<.*>$', ConcurrentRingQueuePrinter)
    printer.add_printer('ConcurrentHashMap', '^Plu::ConcurrentHashMap<.*>$', ConcurrentHashMapPrinter)
    printer.add_printer('ConcurrentHashSet', '^Plu::ConcurrentHashSet<.*>$', ConcurrentHashSetPrinter)
    printer.add_printer('ConcurrentString', '^Plu::ConcurrentString$', ConcurrentStringPrinter)
    return printer


gdb.printing.register_pretty_printer(gdb.current_objfile(), build_pretty_printer(), replace=True)

print("PluSTL pretty printers loaded: DynamicArray, StaticArray, Queue, HashMap, HashSet, "
      "Path/PathW, MoveOnlyFunction, TOwningPointer, TUsePointer, ConcurrentArray, "
      "ConcurrentQueue, ConcurrentRingQueue, ConcurrentHashMap, ConcurrentHashSet, ConcurrentString")
