#ifndef YAML_H
#define YAML_H

/* Just enough YAML for the dashboard file: block mappings and sequences,
 * "- key: value" items, plain and quoted scalars, [a, b] lists and #
 * comments. No anchors, tags or multi-line strings. */

enum { Y_NULL, Y_SCALAR, Y_MAP, Y_SEQ };

typedef struct {
	int type;
	const char *key;  /* in a map, else NULL */
	const char *val;  /* Y_SCALAR */
	int child;        /* first entry of a map or sequence, -1 if empty */
	int next;         /* next sibling, -1 at the end */
	int line;
} ynode_t;

/* Parses text in place (it is cut into strings). Returns the root node,
 * or -1 with a reason in err. */
int yaml_parse(char *text, char *err, int errlen);

const ynode_t *yaml_node(int n);
/* A map's member by key, -1 if absent. */
int yaml_get(int map, const char *key);
/* A scalar's text, or def when n is no scalar. */
const char *yaml_str(int n, const char *def);
int yaml_int(int n, int def);
int yaml_bool(int n, int def);

#endif
