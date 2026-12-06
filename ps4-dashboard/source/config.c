#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "config.h"
#include "yaml.h"

/* config.ini, linked in by embed.c. */
extern const unsigned char config_ini[];
extern const unsigned char config_ini_end[];

static char *trim(char *s)
{
	while (isspace((unsigned char)*s))
		s++;
	char *end = s + strlen(s);
	while (end > s && isspace((unsigned char)end[-1]))
		*--end = '\0';
	return s;
}

static void copy(char *dst, const char *src, size_t len)
{
	strncpy(dst, src, len - 1);
	dst[len - 1] = '\0';
}

/* Entity ids end up inside a Jinja string literal, so only allow the
 * characters Home Assistant allows. */
static int valid_entity_id(const char *id)
{
	const char *dot = strchr(id, '.');
	if (!dot || dot == id || !dot[1] || strlen(id) >= 64)
		return 0;
	for (const char *p = id; *p; p++)
		if (!(islower((unsigned char)*p) || isdigit((unsigned char)*p) ||
		      *p == '_' || *p == '.'))
			return 0;
	return 1;
}

/* Returns the index of id in cfg->entities, adding it when new. */
static int intern(config_t *cfg, const char *id)
{
	if (!valid_entity_id(id))
		return -1;
	for (int i = 0; i < cfg->entity_count; i++)
		if (!strcmp(cfg->entities[i], id))
			return i;
	if (cfg->entity_count >= MAX_ENTITIES)
		return -1;
	copy(cfg->entities[cfg->entity_count], id, sizeof(cfg->entities[0]));
	return cfg->entity_count++;
}

/* tile=<entity>[+<entity>...]|<label>[|<span>] */
static void parse_tile(config_t *cfg, char *val)
{
	if (cfg->tile_count >= MAX_TILES)
		return;
	tile_cfg_t *t = &cfg->tiles[cfg->tile_count];
	memset(t, 0, sizeof(*t));
	t->span = 1;

	char *label = strchr(val, '|');
	if (label) {
		*label++ = '\0';
		char *span = strchr(label, '|');
		if (span) {
			*span++ = '\0';
			t->span = atoi(span) > 1 ? atoi(span) : 1;
		}
		copy(t->label, trim(label), sizeof(t->label));
	}

	if (!strcmp(trim(val), "agenda")) {
		t->agenda = 1;
		cfg->tile_count++;
		return;
	}

	for (char *id = strtok(val, "+"); id; id = strtok(NULL, "+")) {
		int idx = intern(cfg, trim(id));
		if (idx >= 0 && t->entity_count < MAX_TILE_ENTITIES)
			t->entity[t->entity_count++] = idx;
	}
	if (t->entity_count)
		cfg->tile_count++;
}

static void clamp(config_t *cfg)
{
	if (cfg->refresh < 2)
		cfg->refresh = 2;
	if (cfg->columns < 2 || cfg->columns > 5)
		cfg->columns = 4;
	if (cfg->agenda_days < 1 || cfg->agenda_days > 7)
		cfg->agenda_days = 3;
}

int config_load(config_t *cfg, const char *path, char *err, int errlen)
{
	memset(cfg, 0, sizeof(*cfg));
	cfg->port = 8123;
	cfg->refresh = 5;
	cfg->columns = 4;
	cfg->agenda_days = 3;
	cfg->weather = cfg->weather_max = cfg->weather_rain = -1;
	strcpy(cfg->title, "Home Assistant");

	/* The file at path first, then the config.ini linked in at build time. */
	FILE *f = path ? fopen(path, "r") : NULL;
	size_t embedded = config_ini_end - config_ini;
	if (!f && embedded > sizeof("# none\n"))
		f = fmemopen((void *)config_ini, embedded, "r");
	if (!f) {
		snprintf(err, errlen, "%s not found", path ? path : "config.ini");
		return -1;
	}

	char line[512];
	while (fgets(line, sizeof(line), f)) {
		char *l = trim(line);
		if (*l == '#' || *l == ';' || *l == '\0')
			continue;
		char *eq = strchr(l, '=');
		if (!eq)
			continue;
		*eq = '\0';
		char *key = trim(l);
		char *val = trim(eq + 1);

		if (!strcmp(key, "host"))
			copy(cfg->host, val, sizeof(cfg->host));
		else if (!strcmp(key, "port"))
			cfg->port = atoi(val);
		else if (!strcmp(key, "token"))
			copy(cfg->token, val, sizeof(cfg->token));
		else if (!strcmp(key, "title"))
			copy(cfg->title, val, sizeof(cfg->title));
		else if (!strcmp(key, "stream_user"))
			copy(cfg->stream_user, val, sizeof(cfg->stream_user));
		else if (!strcmp(key, "stream_password"))
			copy(cfg->stream_password, val, sizeof(cfg->stream_password));
		else if (!strcmp(key, "timezone"))
			copy(cfg->timezone, val, sizeof(cfg->timezone));
		else if (!strcmp(key, "dashboard"))
			copy(cfg->dashboard, val, sizeof(cfg->dashboard));
		else if (!strcmp(key, "refresh"))
			cfg->refresh = atoi(val);
		else if (!strcmp(key, "columns"))
			cfg->columns = atoi(val);
		else if (!strcmp(key, "weather"))
			cfg->weather = intern(cfg, val);
		else if (!strcmp(key, "weather_max"))
			cfg->weather_max = intern(cfg, val);
		else if (!strcmp(key, "weather_rain"))
			cfg->weather_rain = intern(cfg, val);
		else if (!strcmp(key, "tile"))
			parse_tile(cfg, val);
		else if (!strcmp(key, "favorite") && cfg->favorite_count < MAX_FAVORITES) {
			/* favorite=<name>|<media_content_id>[|<media_content_type>] */
			favorite_cfg_t *fav = &cfg->favorites[cfg->favorite_count];
			char *id = strchr(val, '|');
			if (!id)
				continue;
			*id++ = '\0';
			char *type = strchr(id, '|');
			if (type)
				*type++ = '\0';
			copy(fav->name, trim(val), sizeof(fav->name));
			copy(fav->content_id, trim(id), sizeof(fav->content_id));
			copy(fav->content_type, type ? trim(type) : "playlist", sizeof(fav->content_type));
			/* These go into JSON strings as they are. */
			if (strpbrk(fav->name, "\"\\") || strpbrk(fav->content_id, "\"\\") ||
			    strpbrk(fav->content_type, "\"\\") || !fav->content_id[0])
				continue;
			cfg->favorite_count++;
		}
		else if (!strcmp(key, "agenda_demo"))
			cfg->agenda_demo = atoi(val);
		else if (!strcmp(key, "agenda_days"))
			cfg->agenda_days = atoi(val);
		else if (!strcmp(key, "calendar") && cfg->calendar_count < MAX_CALENDARS) {
			/* calendar=<entity>|<RRGGBB> */
			calendar_cfg_t *c = &cfg->calendars[cfg->calendar_count];
			char *color = strchr(val, '|');
			if (color)
				*color++ = '\0';
			c->color = color ? strtoul(trim(color) + (*trim(color) == '#'), NULL, 16)
					 : 0x5aa9ff;
			if (valid_entity_id(trim(val))) {
				copy(c->entity_id, trim(val), sizeof(c->entity_id));
				cfg->calendar_count++;
			}
		}
	}
	fclose(f);

	clamp(cfg);
	if (!cfg->host[0] || !cfg->token[0]) {
		snprintf(err, errlen, "host and token are required in config.ini");
		return -1;
	}
	if (cfg->tile_count == 0 && !cfg->dashboard[0]) {
		snprintf(err, errlen, "No dashboard= or tile= lines in config.ini");
		return -1;
	}
	return 0;
}

/* ---- dashboard YAML ----------------------------------------------------- */

static int entity_or_fail(config_t *cfg, int node, char *err, int errlen)
{
	const char *id = yaml_str(node, "");
	int idx = intern(cfg, id);
	if (idx < 0) {
		const ynode_t *n = yaml_node(node);
		snprintf(err, errlen, "dashboard line %d: bad entity id '%s'", n ? n->line : 0, id);
	}
	return idx;
}

/* - light.x
 * - entity: light.x | [cover.a, cover.b]
 *   name: Label
 *   span: 2
 * - agenda: true */
static int yaml_tile(config_t *cfg, int node, char *err, int errlen)
{
	if (cfg->tile_count >= MAX_TILES)
		return 0;
	tile_cfg_t *t = &cfg->tiles[cfg->tile_count];
	memset(t, 0, sizeof(*t));
	t->span = 1;

	int ent = node;
	if (yaml_node(node)->type == Y_MAP) {
		ent = yaml_get(node, "entity");
		copy(t->label, yaml_str(yaml_get(node, "name"), ""), sizeof(t->label));
		int span = yaml_int(yaml_get(node, "span"), 1);
		t->span = span > 1 ? span : 1;
		if (yaml_bool(yaml_get(node, "agenda"), 0)) {
			t->agenda = 1;
			cfg->tile_count++;
			return 0;
		}
	}
	const ynode_t *e = yaml_node(ent);
	if (!e) {
		snprintf(err, errlen, "dashboard line %d: tile without entity",
			 yaml_node(node)->line);
		return -1;
	}
	if (e->type == Y_SEQ) {
		for (int c = e->child; c >= 0; c = yaml_node(c)->next) {
			int idx = entity_or_fail(cfg, c, err, errlen);
			if (idx < 0)
				return -1;
			if (t->entity_count < MAX_TILE_ENTITIES)
				t->entity[t->entity_count++] = idx;
		}
	} else {
		int idx = entity_or_fail(cfg, ent, err, errlen);
		if (idx < 0)
			return -1;
		t->entity[t->entity_count++] = idx;
	}
	if (t->entity_count)
		cfg->tile_count++;
	return 0;
}

int config_apply_yaml(config_t *cfg, char *text, char *err, int errlen)
{
	int root = yaml_parse(text, err, errlen);
	if (root < 0)
		return -1;
	if (yaml_node(root)->type != Y_MAP) {
		snprintf(err, errlen, "dashboard: expected keys such as tiles:");
		return -1;
	}

	cfg->entity_count = cfg->tile_count = cfg->calendar_count = cfg->favorite_count = 0;
	cfg->weather = cfg->weather_max = cfg->weather_rain = -1;

	const char *s;
	if ((s = yaml_str(yaml_get(root, "title"), NULL)))
		copy(cfg->title, s, sizeof(cfg->title));
	if ((s = yaml_str(yaml_get(root, "timezone"), NULL)))
		copy(cfg->timezone, s, sizeof(cfg->timezone));
	cfg->columns = yaml_int(yaml_get(root, "columns"), cfg->columns);
	cfg->refresh = yaml_int(yaml_get(root, "refresh"), cfg->refresh);

	int w = yaml_get(root, "weather");
	if (yaml_node(w) && yaml_node(w)->type == Y_SCALAR) {
		cfg->weather = intern(cfg, yaml_str(w, ""));
	} else if (yaml_node(w) && yaml_node(w)->type == Y_MAP) {
		cfg->weather = intern(cfg, yaml_str(yaml_get(w, "entity"), ""));
		cfg->weather_max = intern(cfg, yaml_str(yaml_get(w, "max"), ""));
		cfg->weather_rain = intern(cfg, yaml_str(yaml_get(w, "rain"), ""));
	}

	const ynode_t *tiles = yaml_node(yaml_get(root, "tiles"));
	if (!tiles || tiles->type != Y_SEQ) {
		snprintf(err, errlen, "dashboard: tiles: must be a list");
		return -1;
	}
	for (int c = tiles->child; c >= 0; c = yaml_node(c)->next)
		if (yaml_tile(cfg, c, err, errlen) < 0)
			return -1;

	int a = yaml_get(root, "agenda");
	cfg->agenda_days = yaml_int(yaml_get(a, "days"), cfg->agenda_days);
	cfg->agenda_demo = yaml_bool(yaml_get(a, "demo"), cfg->agenda_demo);
	const ynode_t *cals = yaml_node(yaml_get(a, "calendars"));
	for (int c = cals && cals->type == Y_SEQ ? cals->child : -1; c >= 0;
	     c = yaml_node(c)->next) {
		if (cfg->calendar_count >= MAX_CALENDARS)
			break;
		calendar_cfg_t *cal = &cfg->calendars[cfg->calendar_count];
		const char *id = yaml_node(c)->type == Y_MAP ? yaml_str(yaml_get(c, "entity"), "")
							     : yaml_str(c, "");
		const char *color = yaml_str(yaml_get(c, "color"), "5aa9ff");
		cal->color = strtoul(color + (*color == '#'), NULL, 16);
		if (!valid_entity_id(id)) {
			snprintf(err, errlen, "dashboard line %d: bad calendar '%s'",
				 yaml_node(c)->line, id);
			return -1;
		}
		copy(cal->entity_id, id, sizeof(cal->entity_id));
		cfg->calendar_count++;
	}

	const ynode_t *favs = yaml_node(yaml_get(root, "favorites"));
	for (int c = favs && favs->type == Y_SEQ ? favs->child : -1; c >= 0;
	     c = yaml_node(c)->next) {
		if (cfg->favorite_count >= MAX_FAVORITES)
			break;
		favorite_cfg_t *fav = &cfg->favorites[cfg->favorite_count];
		copy(fav->name, yaml_str(yaml_get(c, "name"), ""), sizeof(fav->name));
		copy(fav->content_id, yaml_str(yaml_get(c, "uri"), ""), sizeof(fav->content_id));
		copy(fav->content_type, yaml_str(yaml_get(c, "type"), "playlist"),
		     sizeof(fav->content_type));
		/* These go into JSON strings as they are. */
		if (strpbrk(fav->name, "\"\\") || strpbrk(fav->content_id, "\"\\") ||
		    strpbrk(fav->content_type, "\"\\") || !fav->content_id[0]) {
			snprintf(err, errlen, "dashboard line %d: favourite needs a uri, without \" or \\",
				 yaml_node(c)->line);
			return -1;
		}
		cfg->favorite_count++;
	}

	clamp(cfg);
	if (!cfg->tile_count) {
		snprintf(err, errlen, "dashboard: no tiles");
		return -1;
	}
	return 0;
}
