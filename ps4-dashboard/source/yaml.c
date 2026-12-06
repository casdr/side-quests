#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yaml.h"

#define MAX_LINES 1024
#define MAX_NODES 1024

static struct { int indent, no; char *text; } lines[MAX_LINES];
static int line_count, cur;
static ynode_t nodes[MAX_NODES];
static int node_count;
static char *err_buf;
static int err_len, failed;

static int fail(int line, const char *msg)
{
	if (!failed)
		snprintf(err_buf, err_len, "dashboard line %d: %s", line, msg);
	failed = 1;
	return -1;
}

static int new_node(int type, int line)
{
	if (node_count >= MAX_NODES)
		return fail(line, "too long");
	ynode_t *n = &nodes[node_count];
	*n = (ynode_t){ type, NULL, NULL, -1, -1, line };
	return node_count++;
}

/* Appends child to parent's entries; *tail is the last one so far. */
static void link(int parent, int *tail, int child)
{
	if (*tail < 0)
		nodes[parent].child = child;
	else
		nodes[*tail].next = child;
	*tail = child;
}

static char *trim(char *s)
{
	while (*s == ' ')
		s++;
	char *e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\r'))
		*--e = '\0';
	return s;
}

/* Skips a quoted string starting at s; returns the char after it. */
static char *skip_quoted(char *s)
{
	char q = *s++;
	for (; *s; s++) {
		if (q == '"' && *s == '\\' && s[1])
			s++;
		else if (*s == q) {
			if (q == '\'' && s[1] == '\'')
				s++;
			else
				return s + 1;
		}
	}
	return s;
}

/* The ':' that ends a key: outside quotes, before a space or the end. */
static char *find_colon(char *t)
{
	if (*t == '[' || *t == '{')
		return NULL;
	for (char *p = t; *p; p++) {
		if (*p == '"' || *p == '\'') {
			if (p != t)
				continue; /* a quote inside a plain scalar */
			p = skip_quoted(p) - 1;
		} else if (*p == ':' && (p[1] == ' ' || p[1] == '\0')) {
			return p;
		}
	}
	return NULL;
}

/* Removes the quotes from a scalar, in place. */
static char *unquote(char *s)
{
	if (*s != '"' && *s != '\'')
		return s;
	char q = *s, *o = s, *p = s + 1;
	for (; *p; p++) {
		if (q == '"' && *p == '\\' && p[1]) {
			p++;
			*o++ = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p;
		} else if (*p == q) {
			if (q == '\'' && p[1] == '\'')
				*o++ = *p++;
			else
				break;
		} else {
			*o++ = *p;
		}
	}
	*o = '\0';
	return s;
}

static int scalar(char *s, int line)
{
	int n = new_node(Y_SCALAR, line);
	if (n >= 0)
		nodes[n].val = unquote(s);
	return n;
}

/* [a, b, "c"]: a sequence of scalars. */
static int flow_list(char *s, int line)
{
	char *end = s + strlen(s) - 1;
	if (*end != ']')
		return fail(line, "unclosed [");
	*end = '\0';
	int seq = new_node(Y_SEQ, line), tail = -1;
	if (seq < 0)
		return -1;
	char *p = s + 1;
	while (*(p = trim(p))) {
		char *item = p;
		if (*p == '"' || *p == '\'')
			p = skip_quoted(p);
		while (*p && *p != ',')
			p++;
		if (*p == ',')
			*p++ = '\0';
		int n = scalar(trim(item), line);
		if (n < 0)
			return -1;
		link(seq, &tail, n);
	}
	return seq;
}

static int is_item(const char *t)
{
	return t[0] == '-' && (t[1] == ' ' || t[1] == '\0');
}

static int parse_block(int indent);
static int parse_seq(int indent);

/* The value after "key:" or "- ". Empty: a nested block, if any. */
static int value(char *s, int line, int indent, int seq_may_align)
{
	if (*s == '[')
		return flow_list(s, line);
	if (*s == '{')
		return fail(line, "{ } maps are not supported, use indented lines");
	if (*s)
		return scalar(s, line);
	if (cur < line_count && lines[cur].indent > indent)
		return parse_block(lines[cur].indent);
	/* key:\n- item at the key's own indent is valid YAML too */
	if (seq_may_align && cur < line_count && lines[cur].indent == indent &&
	    is_item(lines[cur].text))
		return parse_seq(indent);
	return new_node(Y_NULL, line);
}

static int parse_map(int indent)
{
	int map = new_node(Y_MAP, lines[cur].no), tail = -1;
	while (map >= 0 && !failed && cur < line_count && lines[cur].indent == indent &&
	       !is_item(lines[cur].text)) {
		char *t = lines[cur].text;
		int no = lines[cur].no;
		char *colon = find_colon(t);
		if (!colon)
			return fail(no, "expected key: value");
		*colon = '\0';
		char *key = unquote(trim(t));
		cur++;
		int v = value(trim(colon + 1), no, indent, 1);
		if (v < 0)
			return -1;
		nodes[v].key = key;
		link(map, &tail, v);
	}
	if (!failed && cur < line_count && lines[cur].indent > indent)
		return fail(lines[cur].no, "unexpected indent");
	return failed ? -1 : map;
}

static int parse_seq(int indent)
{
	int seq = new_node(Y_SEQ, lines[cur].no), tail = -1;
	while (seq >= 0 && !failed && cur < line_count && lines[cur].indent == indent &&
	       is_item(lines[cur].text)) {
		int no = lines[cur].no;
		char *t = lines[cur].text + 1;
		while (*t == ' ')
			t++;
		int v;
		if (*t && find_colon(t)) {
			/* "- key: value": a map whose keys line up with this one */
			lines[cur].indent += t - lines[cur].text;
			lines[cur].text = t;
			v = parse_map(lines[cur].indent);
		} else {
			cur++;
			v = value(t, no, indent, 0);
		}
		if (v < 0)
			return -1;
		link(seq, &tail, v);
	}
	if (!failed && cur < line_count && lines[cur].indent > indent)
		return fail(lines[cur].no, "unexpected indent");
	return failed ? -1 : seq;
}

static int parse_block(int indent)
{
	return is_item(lines[cur].text) ? parse_seq(indent) : parse_map(indent);
}

/* Cuts off a # comment: at the start, or after a space, outside quotes. */
static void strip_comment(char *t)
{
	for (char *p = t; *p; p++) {
		if ((*p == '"' || *p == '\'') && (p == t || p[-1] == ' ' || p[-1] == '[' ||
						   p[-1] == ',' || p[-1] == '-')) {
			p = skip_quoted(p) - 1;
			if (!*p)
				return;
		} else if (*p == '#' && (p == t || p[-1] == ' ')) {
			*p = '\0';
			return;
		}
	}
}

int yaml_parse(char *text, char *err, int errlen)
{
	err_buf = err;
	err_len = errlen;
	failed = 0;
	line_count = cur = node_count = 0;

	int no = 0;
	for (char *p = text; p && *p;) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		no++;
		int indent = 0;
		while (p[indent] == ' ')
			indent++;
		if (p[indent] == '\t')
			return fail(no, "tabs are not allowed for indenting");
		char *t = p + indent;
		strip_comment(t);
		t = trim(t);
		if (*t && strcmp(t, "---")) {
			if (line_count >= MAX_LINES)
				return fail(no, "too long");
			lines[line_count].indent = indent;
			lines[line_count].no = no;
			lines[line_count].text = t;
			line_count++;
		}
		p = nl ? nl + 1 : NULL;
	}
	if (!line_count)
		return new_node(Y_MAP, 0);
	int root = parse_block(lines[0].indent);
	if (root >= 0 && cur < line_count)
		return fail(lines[cur].no, "unexpected line");
	return root;
}

const ynode_t *yaml_node(int n)
{
	return n >= 0 && n < node_count ? &nodes[n] : NULL;
}

int yaml_get(int map, const char *key)
{
	const ynode_t *m = yaml_node(map);
	if (!m || m->type != Y_MAP)
		return -1;
	for (int c = m->child; c >= 0; c = nodes[c].next)
		if (!strcmp(nodes[c].key, key))
			return c;
	return -1;
}

const char *yaml_str(int n, const char *def)
{
	const ynode_t *s = yaml_node(n);
	return s && s->type == Y_SCALAR ? s->val : def;
}

int yaml_int(int n, int def)
{
	const char *s = yaml_str(n, NULL);
	char *end;
	long v = s ? strtol(s, &end, 10) : 0;
	return s && end != s ? (int)v : def;
}

int yaml_bool(int n, int def)
{
	const char *s = yaml_str(n, NULL);
	if (!s)
		return def;
	if (!strcmp(s, "true") || !strcmp(s, "yes") || !strcmp(s, "on") || !strcmp(s, "1"))
		return 1;
	if (!strcmp(s, "false") || !strcmp(s, "no") || !strcmp(s, "off") || !strcmp(s, "0"))
		return 0;
	return def;
}
