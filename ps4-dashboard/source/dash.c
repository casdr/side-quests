/* The PS4 dashboard YAML: see dashboard.yaml for every key. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dash.h"
#include "yaml.h"

static void copy(char *dst, const char *src, int len)
{
	snprintf(dst, len, "%s", src ? src : "");
}

static int valid_id(const char *id)
{
	const char *dot = strchr(id, '.');
	if (!dot || dot == id || !dot[1] || strlen(id) >= 64)
		return 0;
	for (const char *p = id; *p; p++)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '.'))
			return 0;
	return 1;
}

/* The entity's index in cfg->entities, added when new; -1 if invalid. */
static int intern(config_t *cfg, const char *id)
{
	if (!id || !valid_id(id))
		return -1;
	for (int i = 0; i < cfg->entity_count; i++)
		if (!strcmp(cfg->entities[i], id))
			return i;
	if (cfg->entity_count >= MAX_ENTITIES)
		return -1;
	copy(cfg->entities[cfg->entity_count], id, sizeof(cfg->entities[0]));
	return cfg->entity_count++;
}

static int line_of(int n)
{
	const ynode_t *y = yaml_node(n);
	return y ? y->line : 0;
}

static int entity_at(config_t *cfg, int node, char *err, int errlen)
{
	const char *id = yaml_str(node, "");
	int idx = intern(cfg, id);
	if (idx < 0)
		snprintf(err, errlen, "dashboard line %d: bad entity id '%s' (or too many)",
			 line_of(node), id);
	return idx;
}

static int device(config_t *cfg, int node, char *err, int errlen)
{
	if (cfg->tile_count >= MAX_TILES) {
		snprintf(err, errlen, "dashboard line %d: more than %d devices", line_of(node),
			 MAX_TILES);
		return -1;
	}
	tile_cfg_t *t = &cfg->tiles[cfg->tile_count];
	memset(t, 0, sizeof(*t));
	t->span = 1;
	int ent = node;
	if (yaml_node(node)->type == Y_MAP) {
		ent = yaml_get(node, "entity");
		copy(t->label, yaml_str(yaml_get(node, "name"), ""), sizeof(t->label));
	}
	const ynode_t *e = yaml_node(ent);
	if (!e) {
		snprintf(err, errlen, "dashboard line %d: device without entity", line_of(node));
		return -1;
	}
	if (e->type == Y_SEQ) {
		for (int c = e->child; c >= 0; c = yaml_node(c)->next) {
			int idx = entity_at(cfg, c, err, errlen);
			if (idx < 0)
				return -1;
			if (t->entity_count < MAX_TILE_ENTITIES)
				t->entity[t->entity_count++] = idx;
		}
	} else {
		int idx = entity_at(cfg, ent, err, errlen);
		if (idx < 0)
			return -1;
		t->entity[t->entity_count++] = idx;
	}
	if (t->entity_count)
		cfg->tile_count++;
	return 0;
}

static int type_of(const char *s)
{
	if (!s) return -1;
	if (!strcmp(s, "lights")) return CAT_LIGHTS;
	if (!strcmp(s, "music")) return CAT_MUSIC;
	if (!strcmp(s, "climate")) return CAT_CLIMATE;
	if (!strcmp(s, "covers")) return CAT_COVERS;
	if (!strcmp(s, "other")) return CAT_OTHER;
	return -1;
}

static int type_of_entity(const char *id)
{
	if (!strncmp(id, "light.", 6) || !strncmp(id, "switch.", 7) || !strncmp(id, "fan.", 4))
		return CAT_LIGHTS;
	if (!strncmp(id, "media_player.", 13))
		return CAT_MUSIC;
	if (!strncmp(id, "climate.", 8))
		return CAT_CLIMATE;
	if (!strncmp(id, "cover.", 6))
		return CAT_COVERS;
	return CAT_OTHER;
}

static int category(config_t *cfg, dash_t *d, int node, char *err, int errlen)
{
	if (d->cat_count >= MAX_CATEGORIES)
		return 0;
	category_t *c = &d->cats[d->cat_count];
	memset(c, 0, sizeof(*c));
	copy(c->name, yaml_str(yaml_get(node, "name"), "Devices"), sizeof(c->name));
	c->first_room = d->room_count;
	const ynode_t *rooms = yaml_node(yaml_get(node, "rooms"));
	if (!rooms || rooms->type != Y_SEQ) {
		snprintf(err, errlen, "dashboard line %d: %s needs rooms:", line_of(node), c->name);
		return -1;
	}
	for (int r = rooms->child; r >= 0; r = yaml_node(r)->next) {
		if (d->room_count >= MAX_ROOMS)
			break;
		room_t *room = &d->rooms[d->room_count];
		memset(room, 0, sizeof(*room));
		copy(room->name, yaml_str(yaml_get(r, "name"), "Room"), sizeof(room->name));
		room->category = d->cat_count;
		room->first_tile = cfg->tile_count;
		const ynode_t *devs = yaml_node(yaml_get(r, "devices"));
		if (!devs || devs->type != Y_SEQ) {
			snprintf(err, errlen, "dashboard line %d: %s needs devices:", line_of(r),
				 room->name);
			return -1;
		}
		for (int v = devs->child; v >= 0; v = yaml_node(v)->next)
			if (device(cfg, v, err, errlen) < 0)
				return -1;
		room->tile_count = cfg->tile_count - room->first_tile;
		if (room->tile_count)
			d->room_count++;
	}
	c->room_count = d->room_count - c->first_room;
	if (!c->room_count)
		return 0;
	c->type = type_of(yaml_str(yaml_get(node, "type"), NULL));
	if (c->type < 0)
		c->type = type_of_entity(cfg->entities[cfg->tiles[d->rooms[c->first_room].first_tile].entity[0]]);
	d->cat_count++;
	return 0;
}

static int doorbell(config_t *cfg, dash_t *d, int node, char *err, int errlen)
{
	d->bell_timeout = yaml_int(yaml_get(node, "timeout"), 60);
	const ynode_t *trig = yaml_node(yaml_get(node, "triggers"));
	for (int t = trig && trig->type == Y_SEQ ? trig->child : -1; t >= 0;
	     t = yaml_node(t)->next) {
		if (d->bell_count >= MAX_BELLS)
			break;
		bell_t *b = &d->bells[d->bell_count];
		memset(b, 0, sizeof(*b));
		b->entity = entity_at(cfg, yaml_get(t, "event"), err, errlen);
		if (b->entity < 0)
			return -1;
		copy(b->title, yaml_str(yaml_get(t, "title"), "Doorbell"), sizeof(b->title));
		const char *cam = yaml_str(yaml_get(t, "camera"), "");
		if (*cam && valid_id(cam))
			copy(b->camera, cam, sizeof(b->camera));
		copy(b->camera_label, yaml_str(yaml_get(t, "camera_label"), ""),
		     sizeof(b->camera_label));
		const char *stream = yaml_str(yaml_get(t, "stream"), "");
		if (!strncmp(stream, "http://", 7))
			copy(b->stream, stream, sizeof(b->stream));
		const ynode_t *acts = yaml_node(yaml_get(t, "actions"));
		for (int a = acts && acts->type == Y_SEQ ? acts->child : -1; a >= 0;
		     a = yaml_node(a)->next) {
			if (b->action_count >= MAX_BELL_ACTIONS)
				break;
			bell_action_t *ba = &b->actions[b->action_count];
			const char *service = yaml_str(yaml_get(a, "action"), "");
			const char *id = yaml_str(yaml_get(a, "entity_id"), "");
			const char *dot = strchr(service, '.');
			if (!dot || !valid_id(service) || !valid_id(id)) {
				snprintf(err, errlen, "dashboard line %d: an action needs action: "
					 "domain.service and entity_id:", line_of(a));
				return -1;
			}
			snprintf(ba->service, sizeof(ba->service), "%.*s/%s", (int)(dot - service),
				 service, dot + 1);
			copy(ba->entity_id, id, sizeof(ba->entity_id));
			copy(ba->label, yaml_str(yaml_get(a, "label"), "Do it"), sizeof(ba->label));
			copy(ba->done_label, yaml_str(yaml_get(a, "done_label"), "Done"),
			     sizeof(ba->done_label));
			b->action_count++;
		}
		d->bell_count++;
	}
	return 0;
}

int dash_apply_yaml(config_t *cfg, dash_t *d, char *text, char *err, int errlen)
{
	int root = yaml_parse(text, err, errlen);
	if (root < 0)
		return -1;
	if (yaml_node(root)->type != Y_MAP) {
		snprintf(err, errlen, "dashboard: expected keys such as categories:");
		return -1;
	}
	memset(d, 0, sizeof(*d));
	cfg->entity_count = cfg->tile_count = cfg->calendar_count = cfg->favorite_count = 0;
	cfg->weather = cfg->weather_max = cfg->weather_rain = -1;

	const char *s;
	if ((s = yaml_str(yaml_get(root, "timezone"), NULL)))
		copy(cfg->timezone, s, sizeof(cfg->timezone));
	cfg->refresh = yaml_int(yaml_get(root, "refresh"), 60);
	if (cfg->refresh < 2)
		cfg->refresh = 2;
	d->screensaver = yaml_int(yaml_get(root, "screensaver"), 120);

	int w = yaml_get(root, "weather");
	if (yaml_node(w) && yaml_node(w)->type == Y_SCALAR) {
		cfg->weather = intern(cfg, yaml_str(w, ""));
	} else if (yaml_node(w) && yaml_node(w)->type == Y_MAP) {
		cfg->weather = intern(cfg, yaml_str(yaml_get(w, "entity"), ""));
		cfg->weather_max = intern(cfg, yaml_str(yaml_get(w, "max"), ""));
		cfg->weather_rain = intern(cfg, yaml_str(yaml_get(w, "rain"), ""));
	}

	const ynode_t *cats = yaml_node(yaml_get(root, "categories"));
	if (!cats || cats->type != Y_SEQ) {
		snprintf(err, errlen, "dashboard: categories: must be a list");
		return -1;
	}
	for (int c = cats->child; c >= 0; c = yaml_node(c)->next)
		if (category(cfg, d, c, err, errlen) < 0)
			return -1;

	int a = yaml_get(root, "agenda");
	cfg->agenda_days = yaml_int(yaml_get(a, "days"), 7);
	if (cfg->agenda_days < 1) cfg->agenda_days = 1;
	if (cfg->agenda_days > 31) cfg->agenda_days = 31;
	cfg->agenda_demo = yaml_bool(yaml_get(a, "demo"), 0);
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
		if (!valid_id(id)) {
			snprintf(err, errlen, "dashboard line %d: bad calendar '%s'", line_of(c), id);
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
			snprintf(err, errlen, "dashboard line %d: a favourite needs a uri, without \" or \\",
				 line_of(c));
			return -1;
		}
		cfg->favorite_count++;
	}

	int bell = yaml_get(root, "doorbell");
	if (yaml_node(bell) && doorbell(cfg, d, bell, err, errlen) < 0)
		return -1;

	if (!d->cat_count && !cfg->calendar_count) {
		snprintf(err, errlen, "dashboard: no rooms with devices");
		return -1;
	}
	return 0;
}
