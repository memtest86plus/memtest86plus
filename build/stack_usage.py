#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Print the deepest BSP and AP call graph stack traces from GCC stack usage data."""

import argparse
from collections import defaultdict
from pathlib import Path
import re
import sys


NODE_RE = re.compile(r'^node: \{ title: "((?:\\.|[^"\\])*)" label: "((?:\\.|[^"\\])*)"')
EDGE_RE = re.compile(r'^edge: \{ sourcename: "((?:\\.|[^"\\])*)" targetname: "((?:\\.|[^"\\])*)"')
BYTES_RE = re.compile(r'^(\d+) bytes \((static|dynamic|bounded)(?:,(?:static|dynamic|bounded))*\)$')
SU_RE = re.compile(r'^(.*):(\d+):(\d+):([^\t:]+)\t(\d+)\t((?:static|dynamic|bounded)(?:,(?:static|dynamic|bounded))*)$')

class Node:
    __slots__ = ('node_id', 'title', 'name', 'location', 'stack', 'qualifier')

    def __init__(self, node_id, title, name, location, stack, qualifier):
        self.node_id = node_id
        self.title = title
        self.name = name
        self.location = location
        self.stack = stack
        self.qualifier = qualifier


def vcg_unescape(value):
    """Decode the small set of backslash escapes used in VCG labels."""
    if '\\' not in value:
        return value
    escapes = {'n': '\n', 't': '\t', 'r': '\r', '"': '"', '\\': '\\'}
    result = []
    index = 0
    while index < len(value):
        char = value[index]
        if char == '\\' and index + 1 < len(value):
            index += 1
            result.append(escapes.get(value[index], value[index]))
        else:
            result.append(char)
        index += 1
    return ''.join(result)


def parse_su(path):
    """Return {(location, function): (stack_bytes, qualifier)} for one .su file."""
    entries = {}
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        if not line:
            continue
        match = SU_RE.match(line)
        if match is None:
            raise SystemExit(f'{path}: malformed stack usage line: {line}')
        source, line_no, column, function, stack, qualifier = match.groups()
        location = f'{source}:{line_no}:{column}'
        entries[(location, function)] = (int(stack), qualifier)
    return entries


def collect_ci_files(paths):
    ci_files = set()
    missing_ci = []
    for path in paths:
        if not path.exists():
            raise SystemExit(f'{path}: no such file or directory')
        if path.is_dir():
            ci_files.update(path.rglob('*.ci'))
        elif path.suffix == '.o':
            ci_path = path.with_suffix('.ci')
            if ci_path.exists():
                ci_files.add(ci_path)
            elif path.with_suffix('.su').exists():
                missing_ci.append(ci_path)
        elif path.suffix == '.ci':
            ci_files.add(path)
        else:
            raise SystemExit(f'{path}: expected a directory, .o, or .ci path')
    if missing_ci:
        raise SystemExit(
            f'{missing_ci[0]}: call graph file missing; rebuild with GCC '
            'and -fcallgraph-info=su after cleaning')
    if not ci_files:
        raise SystemExit(
            'no .ci call graph files found; rebuild with GCC '
            'and -fcallgraph-info=su after cleaning')
    return sorted(ci_files)


def parse_build(paths):
    ci_files = collect_ci_files(paths)
    missing_su = []
    nodes = []
    local_maps = {}
    raw_edges = []

    for ci_path in ci_files:
        su_path = ci_path.with_suffix('.su')
        if su_path.exists():
            su_entries = parse_su(su_path)
        else:
            su_entries = {}
            missing_su.append(su_path)
        local = {}
        for line in ci_path.read_text(encoding='utf-8', errors='replace').splitlines():
            if line.startswith('node: {'):
                match = NODE_RE.match(line)
                if match is None:
                    continue
                title = vcg_unescape(match.group(1))
                label = vcg_unescape(match.group(2))
                parts = label.split('\n')
                name = parts[0]
                location = parts[1] if len(parts) > 1 else ''
                stack = None
                qualifier = None
                if len(parts) > 2:
                    bytes_match = BYTES_RE.match(parts[2])
                    if bytes_match is not None:
                        stack = int(bytes_match.group(1))
                        qualifier = bytes_match.group(2)
                if stack is None:
                    continue
                if (location, name) in su_entries:
                    stack, qualifier = su_entries[(location, name)]
                node_id = len(nodes)
                node = Node(node_id, title, name, location, stack, qualifier)
                nodes.append(node)
                local[title] = node_id
            elif line.startswith('edge: {'):
                match = EDGE_RE.match(line)
                if match is not None:
                    raw_edges.append(
                        (ci_path, vcg_unescape(match.group(1)), vcg_unescape(match.group(2))))
        local_maps[ci_path] = local

    if missing_su:
        sample = missing_su[0]
        raise SystemExit(
            f'{sample}: stack usage file missing; rebuild after cleaning')

    by_title = defaultdict(list)
    by_name = defaultdict(list)
    for node in nodes:
        by_title[node.title].append(node.node_id)
        by_name[node.name].append(node.node_id)

    def resolve(ci_path, title):
        if title == '__indirect_call':
            return None
        local = local_maps[ci_path]
        node_id = local.get(title)
        if node_id is not None:
            return node_id
        ids = by_title.get(title)
        if ids and len(ids) == 1:
            return ids[0]
        name = title.rsplit(':', 1)[-1] if ':' in title else title
        ids = by_name.get(name)
        if not ids:
            return None
        if len(ids) == 1:
            return ids[0]
        same_object = [node_id for node_id in ids
                       if nodes[node_id].title in local.values()]
        if same_object:
            return same_object[0]
        # Duplicate names from inlined header helpers: use the deepest copy.
        return max(ids, key=lambda node_id: (nodes[node_id].stack, nodes[node_id].title))

    adjacency = [set() for _ in nodes]
    for ci_path, source_title, target_title in raw_edges:
        source = resolve(ci_path, source_title)
        target = resolve(ci_path, target_title)
        if source is not None and target is not None:
            adjacency[source].add(target)

    return nodes, adjacency


TOKEN_RE = re.compile(
    r'[A-Za-z_]\w*|0[xX][0-9A-Fa-f]+[uUlL]*|\d+[uUlL]*|'
    r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|'
    r'##|\.\.\.|==|!=|<=|>=|&&|\|\||<<=|>>=|->|\+\+|--|'
    r'\+=|-=|\*=|/=|%=|&=|\|=|\^=|<<|>>|[{}()\[\];,?:~!%^&*+\-/=<>|.#]')
MACRO_RE = re.compile(r'^\s*#\s*define\s+([A-Za-z_]\w*)(\(([^)]*)\))?\s*(.*)$')
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*"([^"]+)"')

NON_CALL_IDENTIFIERS = frozenset({
    'if', 'else', 'while', 'do', 'for', 'switch', 'case', 'default',
    'return', 'break', 'continue', 'goto', 'sizeof', '_Alignof', 'alignof',
    'typeof', '__typeof__', '__attribute__', '__asm__', '__volatile__', 'asm',
})


def strip_comments(text):
    """Remove C comments while preserving strings, characters and line breaks."""
    result = []
    index = 0
    state = 'code'
    length = len(text)
    while index < length:
        char = text[index]
        following = text[index + 1] if index + 1 < length else ''
        if state == 'code':
            if char == '/' and following == '/':
                state = 'line'
                result.extend('  ')
                index += 2
            elif char == '/' and following == '*':
                state = 'block'
                result.extend('  ')
                index += 2
            elif char == '"':
                state = 'string'
                result.append(char)
                index += 1
            elif char == "'":
                state = 'char'
                result.append(char)
                index += 1
            else:
                result.append(char)
                index += 1
        elif state == 'line':
            if char == '\n':
                state = 'code'
                result.append(char)
            else:
                result.append(' ')
            index += 1
        elif state == 'block':
            if char == '*' and following == '/':
                state = 'code'
                result.extend('  ')
                index += 2
            else:
                result.append('\n' if char == '\n' else ' ')
                index += 1
        else:
            result.append(char)
            index += 1
            if char == '\\' and index < length:
                result.append(text[index])
                index += 1
            elif char == ('"' if state == 'string' else "'"):
                state = 'code'
    return ''.join(result)


def tokenize(text):
    return TOKEN_RE.findall(text)


def matching_delimiters(tokens):
    pairs = {}
    stack = []
    opening = {'(': ')', '[': ']', '{': '}'}
    closing = {')', ']', '}'}
    for index, token in enumerate(tokens):
        if token in opening:
            stack.append((token, index))
        elif token in closing and stack and opening[stack[-1][0]] == token:
            _, start = stack.pop()
            pairs[start] = index
            pairs[index] = start
    return pairs


def parse_function_definitions(tokens, functions):
    """Extract function bodies from a top-level token stream."""
    index = 0
    length = len(tokens)
    while index < length:
        token = tokens[index]
        if (token.isidentifier() and index + 1 < length and tokens[index + 1] == '('):
            pairs = matching_delimiters(tokens[index + 1:])
            close = pairs.get(0)
            if close is not None:
                close += index + 1
                body_open = close + 1
                if body_open < length and tokens[body_open] == '{':
                    body_pairs = matching_delimiters(tokens[body_open:])
                    body_close = body_pairs.get(0)
                    if body_close is not None:
                        body_close += body_open
                        functions.setdefault(token, tokens[body_open + 1:body_close])
                        index = body_close + 1
                        continue
        if token == '{':
            pairs = matching_delimiters(tokens[index:])
            close = pairs.get(0)
            index = index + close + 1 if close is not None else length
        else:
            index += 1


def parse_macro_parameters(text):
    if text is None:
        return None
    if not text.strip():
        return []
    params = []
    for param in text.split(','):
        param = param.strip()
        if param == '...':
            params.append('__VA_ARGS__')
        elif param.endswith('...'):
            params.append(param[:-3].strip())
        elif param:
            params.append(param)
    return params


def split_macro_arguments(tokens, open_index):
    args = []
    current = []
    depth = 0
    index = open_index + 1
    while index < len(tokens):
        token = tokens[index]
        if token in '([{':
            depth += 1
            current.append(token)
        elif token in ')]}':
            if token == ')' and depth == 0:
                if current or args:
                    args.append(current)
                return args, index + 1
            depth -= 1
            current.append(token)
        elif token == ',' and depth == 0:
            args.append(current)
            current = []
        else:
            current.append(token)
        index += 1
    return None, None


def substitute_macro(body, params, args):
    mapping = {}
    varargs = bool(params) and params[-1] == '__VA_ARGS__'
    fixed = params[:-1] if varargs else params
    for index, param in enumerate(fixed):
        mapping[param] = args[index] if index < len(args) else []
    if varargs:
        rest = []
        for index, arg in enumerate(args[len(fixed):]):
            if index:
                rest.append(',')
            rest.extend(arg)
        mapping['__VA_ARGS__'] = rest
    output = []
    for token in body:
        output.extend(mapping.get(token, [token]))
    return output


def expand_macros(tokens, macros, active=frozenset(), depth=0):
    if depth > 32:
        return tokens
    output = []
    index = 0
    while index < len(tokens):
        token = tokens[index]
        macro = macros.get(token)
        if macro is not None and token not in active:
            params, body, complex_macro = macro
            if not complex_macro:
                if params is None:
                    interesting = any(body_token in macros for body_token in body) or any(
                        body[position + 1] == '(' for position in range(len(body) - 1))
                    if interesting:
                        output.extend(expand_macros(body, macros, active | {token}, depth + 1))
                        index += 1
                        continue
                elif index + 1 < len(tokens) and tokens[index + 1] == '(':
                    args, next_index = split_macro_arguments(tokens, index + 1)
                    if args is not None:
                        substituted = substitute_macro(body, params, args)
                        output.extend(expand_macros(
                            substituted, macros, active | {token}, depth + 1))
                        index = next_index
                        continue
        output.append(token)
        index += 1
    return output


def resolve_local_include(source_dir, name, include_dirs):
    for directory in [source_dir, *include_dirs]:
        candidate = directory / name
        if candidate.is_file():
            return candidate.resolve()
    return None


def discover_include_dirs(root):
    roots = [root / name for name in ('app', 'boot', 'lib', 'system', 'tests')]
    directories = set()
    for base in roots:
        if not base.is_dir():
            continue
        for path in base.rglob('*'):
            if path.is_file() and path.suffix in ('.c', '.h'):
                directories.add(path.parent.resolve())
    return sorted(directories, key=lambda path: path.as_posix())


def load_source_tree(main_path):
    root = main_path.parent.parent
    include_dirs = discover_include_dirs(root)
    visited = set()
    macros = {}
    functions = {}

    def visit(path):
        path = path.resolve()
        if path in visited:
            return
        visited.add(path)
        text = strip_comments(path.read_text(encoding='utf-8', errors='replace'))
        text = re.sub(r'\\\r?\n', ' ', text)
        code_lines = []
        for line in text.splitlines():
            if line.lstrip().startswith('#'):
                include = INCLUDE_RE.match(line)
                if include is not None:
                    target = resolve_local_include(path.parent, include.group(1), include_dirs)
                    if target is not None:
                        visit(target)
                macro = MACRO_RE.match(line)
                if macro is not None:
                    name = macro.group(1)
                    params = parse_macro_parameters(macro.group(3))
                    body_text = macro.group(4)
                    body_tokens = tokenize(body_text)
                    complex_macro = any(token in ('#', '##') for token in body_tokens)
                    macros.setdefault(name, (params, body_tokens, complex_macro))
                continue
            code_lines.append(line)
        if path.suffix == '.c':
            tokens = tokenize('\n'.join(code_lines))
            parse_function_definitions(tokens, functions)

    visit(main_path)
    return functions, macros


def scan_call_identifiers(tokens):
    for index, token in enumerate(tokens):
        if not token.isidentifier() or token in NON_CALL_IDENTIFIERS:
            continue
        if index + 1 >= len(tokens) or tokens[index + 1] != '(':
            continue
        if index > 0 and tokens[index - 1] in ('.', '->'):
            continue
        yield token


def evaluate_ap_condition(tokens):
    """Return True/False when a condition is known for an AP (my_cpu != 0)."""
    while tokens and tokens[0] == '(' and tokens[-1] == ')':
        pairs = matching_delimiters(tokens)
        if pairs.get(0) != len(tokens) - 1:
            break
        tokens = tokens[1:-1]
    if not tokens:
        return None

    def split_top_level(operator):
        parts = []
        start = 0
        depth = 0
        for index, token in enumerate(tokens):
            if token in '([{':
                depth += 1
            elif token in ')]}':
                depth -= 1
            elif depth == 0 and token == operator:
                parts.append(tokens[start:index])
                start = index + 1
        if parts:
            parts.append(tokens[start:])
        return parts

    for operator, true_if_any in (('||', True), ('&&', False)):
        parts = split_top_level(operator)
        if len(parts) > 1:
            values = [evaluate_ap_condition(part) for part in parts]
            if true_if_any:
                if True in values:
                    return True
                if all(value is False for value in values):
                    return False
                return None
            if False in values:
                return False
            if all(value is True for value in values):
                return True
            return None
    if tokens[0] == '!':
        value = evaluate_ap_condition(tokens[1:])
        return None if value is None else not value

    if len(tokens) == 3:
        left, operator, right = tokens
        if operator in ('==', '!=', '<', '<=', '>', '>='):
            if left == 'my_cpu' and re.fullmatch(r'\d+', right):
                literal = int(right)
                if literal not in (0, 1):
                    return None
                value = 1
                return {
                    '==': value == literal,
                    '!=': value != literal,
                    '<': value < literal,
                    '<=': value <= literal,
                    '>': value > literal,
                    '>=': value >= literal,
                }[operator]
            if right == 'my_cpu' and re.fullmatch(r'\d+', left):
                literal = int(left)
                if literal not in (0, 1):
                    return None
                value = 1
                return {
                    '==': literal == value,
                    '!=': literal != value,
                    '<': literal < value,
                    '<=': literal <= value,
                    '>': literal > value,
                    '>=': literal >= value,
                }[operator]
    return None


class APCallWalker:
    def __init__(self, functions, macros):
        self.functions = functions
        self.macros = macros
        self.calls = set()
        self.active = []
        self.expanded_bodies = {}

    def expanded_body(self, name):
        body = self.expanded_bodies.get(name)
        if body is None:
            body = expand_macros(self.functions[name], self.macros)
            self.expanded_bodies[name] = body
        return body

    def collect_function(self, name):
        if name not in self.functions or name in self.active:
            return
        self.active.append(name)
        tokens = self.expanded_body(name)
        pairs = matching_delimiters(tokens)
        self.walk_range(tokens, pairs, 0, len(tokens), True)
        self.active.pop()

    def scan_calls(self, tokens, collect):
        if not collect:
            return
        for name in scan_call_identifiers(tokens):
            self.calls.add(name)
            if name in self.functions:
                self.collect_function(name)

    def find_semicolon(self, tokens, index, end):
        depth = 0
        while index < end:
            token = tokens[index]
            if token in '([{':
                depth += 1
            elif token in ')]}':
                depth -= 1
            elif token == ';' and depth == 0:
                return index
            index += 1
        return end

    def walk_range(self, tokens, pairs, start, end, collect):
        index = start
        falls = True
        while index < end:
            index, falls = self.walk_statement(tokens, pairs, index, end, collect)
            if not falls:
                break
        return falls

    def walk_statement(self, tokens, pairs, index, end, collect):
        if index >= end:
            return end, True
        token = tokens[index]
        if token == ';':
            return index + 1, True
        if token == '{':
            close = pairs.get(index, end)
            falls = self.walk_range(tokens, pairs, index + 1, close, collect)
            return close + 1, falls
        if token == 'if':
            open_paren = index + 1
            if open_paren >= end or tokens[open_paren] != '(':
                return self.walk_generic_statement(tokens, pairs, index, end, collect)
            close_paren = pairs.get(open_paren, end)
            condition = tokens[open_paren + 1:close_paren]
            self.scan_calls(condition, collect)
            truth = evaluate_ap_condition(condition)
            then_index, then_falls = self.walk_statement(
                tokens, pairs, close_paren + 1, end, collect and truth is not False)
            else_index = then_index
            else_falls = True
            if else_index < end and tokens[else_index] == 'else':
                else_index, else_falls = self.walk_statement(
                    tokens, pairs, else_index + 1, end, collect and truth is not True)
            if not collect:
                return else_index, False
            if truth is True:
                return else_index, then_falls
            if truth is False:
                return else_index, else_falls
            return else_index, then_falls or else_falls
        if token in ('while', 'for', 'switch'):
            open_paren = index + 1
            if open_paren >= end or tokens[open_paren] != '(':
                return self.walk_generic_statement(tokens, pairs, index, end, collect)
            close_paren = pairs.get(open_paren, end)
            self.scan_calls(tokens[open_paren + 1:close_paren], collect)
            body_start = close_paren + 1
            if token == 'switch' and body_start < end and tokens[body_start] == '{':
                close_brace = pairs.get(body_start, end)
                if collect:
                    self.walk_switch_body(tokens, pairs, body_start + 1, close_brace)
                return close_brace + 1, True
            body_index, _ = self.walk_statement(tokens, pairs, body_start, end, collect)
            return body_index, True
        if token == 'do':
            body_index, _ = self.walk_statement(tokens, pairs, index + 1, end, collect)
            if body_index < end and tokens[body_index] == 'while':
                open_paren = body_index + 1
                if open_paren < end and tokens[open_paren] == '(':
                    close_paren = pairs.get(open_paren, end)
                    self.scan_calls(tokens[open_paren + 1:close_paren], collect)
                    after = close_paren + 1
                    if after < end and tokens[after] == ';':
                        after += 1
                    return after, True
            return body_index, True
        if token == 'return':
            semi = self.find_semicolon(tokens, index + 1, end)
            self.scan_calls(tokens[index + 1:semi], collect)
            return semi + 1, False
        if token in ('break', 'continue', 'goto'):
            semi = self.find_semicolon(tokens, index + 1, end)
            return semi + 1, False
        return self.walk_generic_statement(tokens, pairs, index, end, collect)

    def walk_generic_statement(self, tokens, pairs, index, end, collect):
        semi = self.find_semicolon(tokens, index, end)
        self.scan_calls(tokens[index:semi], collect)
        return min(semi + 1, end), True

    def walk_switch_body(self, tokens, pairs, start, end):
        boundaries = []
        depth = 0
        index = start
        while index < end:
            token = tokens[index]
            if token in '([{':
                depth += 1
            elif token in ')]}':
                depth -= 1
            elif depth == 0 and token in ('case', 'default'):
                label_start = index
                label_end = index + 1
                label_depth = 0
                while label_end < end:
                    label_token = tokens[label_end]
                    if label_token in '([{':
                        label_depth += 1
                    elif label_token in ')]}':
                        label_depth -= 1
                    elif label_token == ':' and label_depth == 0:
                        break
                    label_end += 1
                if label_end < end:
                    boundaries.append((label_start, label_end + 1))
                    index = label_end + 1
                    continue
            index += 1
        for position, (label_start, body_start) in enumerate(boundaries):
            body_end = boundaries[position + 1][0] if position + 1 < len(boundaries) else end
            self.scan_calls(tokens[label_start + 1:body_start - 1], True)
            self.walk_range(tokens, pairs, body_start, body_end, True)


def parse_ap_main_callees(main_path):
    functions, macros = load_source_tree(main_path)
    if 'main' not in functions:
        raise SystemExit(f'{main_path}: could not parse main() function')
    walker = APCallWalker(functions, macros)
    walker.collect_function('main')
    walker.calls.discard('main')
    return walker.calls


def strongly_connected_components(nodes, adjacency):
    """Tarjan's algorithm, returning components and per-node component ids."""
    index = 0
    indices = {}
    lowlinks = {}
    stack = []
    on_stack = set()
    components = []
    sys.setrecursionlimit(max(10000, len(nodes) * 4))

    def visit(node_id):
        nonlocal index
        indices[node_id] = index
        lowlinks[node_id] = index
        index += 1
        stack.append(node_id)
        on_stack.add(node_id)
        for successor in sorted(adjacency[node_id]):
            if successor not in indices:
                visit(successor)
                lowlinks[node_id] = min(lowlinks[node_id], lowlinks[successor])
            elif successor in on_stack:
                lowlinks[node_id] = min(lowlinks[node_id], indices[successor])
        if lowlinks[node_id] == indices[node_id]:
            component = []
            while True:
                member = stack.pop()
                on_stack.remove(member)
                component.append(member)
                if member == node_id:
                    break
            components.append(component)

    for node in nodes:
        if node.node_id not in indices:
            visit(node.node_id)

    component_of = {}
    for component_id, component in enumerate(components):
        for node_id in component:
            component_of[node_id] = component_id
    return components, component_of


def stack_component_info(nodes, adjacency):
    components, component_of = strongly_connected_components(nodes, adjacency)
    node_bits = {}
    cyclic_nodes = set()
    for component_id, component in enumerate(components):
        cyclic = len(component) > 1
        if not cyclic:
            node_id = component[0]
            cyclic = node_id in adjacency[node_id]
        for bit, node_id in enumerate(sorted(component)):
            node_bits[node_id] = 1 << bit
            if cyclic:
                cyclic_nodes.add(node_id)
    return component_of, node_bits, cyclic_nodes


def longest_simple_paths(nodes, adjacency, component_of, node_bits):
    """Return a memoized function finding the deepest simple path from a node."""
    memo = {}

    def best(node_id, visited_mask):
        key = (node_id, visited_mask)
        cached = memo.get(key)
        if cached is not None:
            return cached
        best_total = nodes[node_id].stack
        best_path = (node_id,)
        for successor in sorted(adjacency[node_id],
                                key=lambda node: (nodes[node].name, nodes[node].location)):
            if component_of[successor] == component_of[node_id]:
                bit = node_bits[successor]
                if visited_mask & bit:
                    continue
                next_mask = visited_mask | bit
            else:
                next_mask = node_bits[successor]
            child_total, child_path = best(successor, next_mask)
            total = nodes[node_id].stack + child_total
            path = (node_id,) + child_path
            if (total, len(path)) > (best_total, len(best_path)):
                best_total = total
                best_path = path
        result = (best_total, best_path)
        memo[key] = result
        return result

    return best


def stack_traces(nodes, adjacency, ap_main_callees):
    component_of, node_bits, cyclic_nodes = stack_component_info(nodes, adjacency)
    best = longest_simple_paths(nodes, adjacency, component_of, node_bits)

    main_nodes = [node for node in nodes if node.name == 'main']
    if not main_nodes:
        raise SystemExit('call graph contains no main() function')
    main_node = max(main_nodes, key=lambda node: (node.stack, node.location))

    bsp_total, bsp_path = best(main_node.node_id, node_bits[main_node.node_id])
    bsp_frames = [nodes[node_id] for node_id in bsp_path]

    ap_children = [successor for successor in adjacency[main_node.node_id]
                   if nodes[successor].name in ap_main_callees]
    if not ap_children:
        raise SystemExit('main() has no recognized AP stack callees parsed from app/main.c')
    ap_total = -1
    ap_path = ()
    for child in ap_children:
        if component_of[child] == component_of[main_node.node_id]:
            continue
        child_total, child_path = best(child, node_bits[child])
        total = main_node.stack + child_total
        path = (main_node.node_id,) + child_path
        if (total, len(path)) > (ap_total, len(ap_path)):
            ap_total = total
            ap_path = path
    if ap_total < 0:
        raise SystemExit('main() has no usable AP stack callees parsed from app/main.c')
    ap_frames = [nodes[node_id] for node_id in ap_path]
    return bsp_total, bsp_frames, ap_total, ap_frames, cyclic_nodes


def print_trace(label, total, frames, cyclic_nodes):
    width = max((len(node.name) for node in frames), default=0)
    print(f'Deepest {label} stack trace: {total} bytes')
    for node in frames:
        qualifier = '' if node.qualifier == 'static' else f' ({node.qualifier})'
        print(f'{node.stack:7d}  {node.name:<{width}}  {node.location}{qualifier}')
    if any(node.node_id in cyclic_nodes for node in frames):
        print('        note: trace enters a recursive cycle; cyclic frames are shown once')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('paths', nargs='*', type=Path,
                        help='build directory or object files (default: current directory)')
    args = parser.parse_args()
    repo_root = Path(__file__).resolve().parents[1]
    ap_main_callees = parse_ap_main_callees(repo_root / 'app' / 'main.c')
    nodes, adjacency = parse_build(args.paths or [Path('.')])
    bsp_total, bsp_frames, ap_total, ap_frames, cyclic_nodes = stack_traces(
        nodes, adjacency, ap_main_callees)
    print_trace('BSP', bsp_total, bsp_frames, cyclic_nodes)
    print()
    print_trace('AP', ap_total, ap_frames, cyclic_nodes)


if __name__ == '__main__':
    main()
