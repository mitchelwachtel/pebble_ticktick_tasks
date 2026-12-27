#include <pebble.h>

#define MAX_ROWS 60
#define TEXT_LEN 64

// Keep in step with the constants in src/pkjs/index.js
enum { BEGIN_TASKS = 1, BEGIN_LISTS, ITEM, END, STATUS, DONE_OK, DONE_FAIL, ADDED, ADD_FAIL, DEFAULT_SET };
enum { SHOW_LIST = 10, GET_LISTS, COMPLETE, REFRESH, ADD, SET_DEFAULT };

typedef struct {
  char text[TEXT_LEN];
  uint8_t index;   // position in the phone's copy of the list
  bool pending;    // checked off, waiting for TickTick to confirm
} Row;

typedef struct {
  Window *window;
  MenuLayer *menu;
  Row *rows;
  int count, total;
  int32_t gen;
  char title[32];
  char status[96];  // shown when there are no rows
} List;

static List s_tasks, s_lists;
static AppTimer *s_timeout;
static const char *s_notice;  // temporary header text
static char s_lists_notice[48];  // same, for the list picker
#ifdef PBL_MICROPHONE
static DictationSession *s_dictation;
static int32_t s_dictation_gen;  // list that was showing when dictation began
#endif

// Copy, truncating to fit the buffer
static void copy(char *to, const char *from, size_t size) {
  strncpy(to, from, size - 1);
  to[size - 1] = '\0';
}

static void reload(List *list) {
  if (list->menu) menu_layer_reload_data(list->menu);
}

static void set_status(List *list, const char *text) {
  list->count = 0;
  list->total = 0;
  copy(list->status, text, sizeof(list->status));
  reload(list);
}

static bool send_message(int type, int32_t gen, int index) {
  DictionaryIterator *out;
  if (app_message_outbox_begin(&out) != APP_MSG_OK) return false;
  dict_write_int32(out, MESSAGE_KEY_Type, type);
  dict_write_int32(out, MESSAGE_KEY_Gen, gen);
  dict_write_int32(out, MESSAGE_KEY_Index, index);
  return app_message_outbox_send() == APP_MSG_OK;
}

static void cancel_timeout(void) {
  if (s_timeout) app_timer_cancel(s_timeout);
  s_timeout = NULL;
}

static void timed_out(void *context) {
  s_timeout = NULL;
  set_status(&s_tasks, "No reply from phone. Press Select to retry");
}

static void start_timeout(void) {
  cancel_timeout();
  s_timeout = app_timer_register(20000, timed_out, NULL);
}

// ---- drawing ----
static GFont row_font(void) {
  return fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD);
}

static const char *row_text(List *list, int row) {
  return list->count ? list->rows[row].text : list->status;
}

static GSize text_size(const char *text, int width) {
  return graphics_text_layout_get_content_size(text, row_font(), GRect(0, 0, width, 56),
      GTextOverflowModeTrailingEllipsis, PBL_IF_ROUND_ELSE(GTextAlignmentCenter, GTextAlignmentLeft));
}

static uint16_t num_rows(MenuLayer *menu, uint16_t section, void *context) {
  List *list = context;
  return list->count ? list->count : 1;
}

static int16_t header_height(MenuLayer *menu, uint16_t section, void *context) {
  return MENU_CELL_BASIC_HEADER_HEIGHT;
}

static void draw_header(GContext *ctx, const Layer *cell, uint16_t section, void *context) {
  List *list = context;
  char header[64];
  if (list == &s_tasks && s_notice) {
    snprintf(header, sizeof(header), "%s", s_notice);
  } else if (list == &s_lists && s_lists_notice[0]) {
    snprintf(header, sizeof(header), "%s", s_lists_notice);
  } else if (list->total > MAX_ROWS) {
    snprintf(header, sizeof(header), "%s (+%d more)", list->title, list->total - MAX_ROWS);
  } else {
    snprintf(header, sizeof(header), "%s", list->title);
  }
  menu_cell_basic_header_draw(ctx, cell, header);
}

static int16_t cell_height(MenuLayer *menu, MenuIndex *index, void *context) {
  List *list = context;
  int width = layer_get_bounds(menu_layer_get_layer(menu)).size.w - PBL_IF_ROUND_ELSE(36, 10);
  int height = text_size(row_text(list, index->row), width).h + 12;
  return height < 36 ? 36 : height;
}

static void draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  List *list = context;
  GRect bounds = layer_get_bounds(cell);
  int inset = PBL_IF_ROUND_ELSE(18, 5);
  const char *text = row_text(list, index->row);
  GSize size = text_size(text, bounds.size.w - 2 * inset);
  GRect box = GRect(inset, (bounds.size.h - size.h) / 2 - 4, bounds.size.w - 2 * inset, size.h + 4);
  graphics_draw_text(ctx, text, row_font(), box, GTextOverflowModeTrailingEllipsis,
      PBL_IF_ROUND_ELSE(GTextAlignmentCenter, GTextAlignmentLeft), NULL);

  if (list->count && list->rows[index->row].pending) {
    // Strike the item through while it is being saved
    graphics_context_set_stroke_color(ctx,
        menu_cell_layer_is_highlighted(cell) ? GColorWhite : GColorBlack);
    graphics_context_set_stroke_width(ctx, 3);
    int y = bounds.size.h / 2;
    graphics_draw_line(ctx, GPoint(inset, y), GPoint(bounds.size.w - inset, y));
  }
}

// ---- buttons ----
static void task_select(MenuLayer *menu, MenuIndex *index, void *context) {
  if (!s_tasks.count) {  // empty list or error message: Select retries
    set_status(&s_tasks, "Loading...");
    if (send_message(REFRESH, 0, 0)) start_timeout();
    else set_status(&s_tasks, "Phone not connected. Press Select to retry");
    return;
  }
  Row *row = &s_tasks.rows[index->row];
  if (row->pending) return;
  s_notice = NULL;
  if (send_message(COMPLETE, s_tasks.gen, row->index)) {
    row->pending = true;
    vibes_short_pulse();
  } else {
    vibes_double_pulse();
  }
  layer_mark_dirty(menu_layer_get_layer(menu));
}

static void task_long_select(MenuLayer *menu, MenuIndex *index, void *context) {
  s_lists_notice[0] = '\0';
  set_status(&s_lists, "Loading...");
  window_stack_push(s_lists.window, true);
  if (!send_message(GET_LISTS, 0, 0)) set_status(&s_lists, "Phone busy. Go back and try again");
}

static void list_select(MenuLayer *menu, MenuIndex *index, void *context) {
  if (!s_lists.count) return;
  Row *row = &s_lists.rows[index->row];
  if (!send_message(SHOW_LIST, s_lists.gen, row->index)) {
    vibes_double_pulse();
    return;
  }
  s_notice = NULL;
  s_tasks.gen = 0;
  copy(s_tasks.title, row->text, sizeof(s_tasks.title));
  set_status(&s_tasks, "Loading...");
  menu_layer_set_selected_index(s_tasks.menu, MenuIndex(0, 0), MenuRowAlignTop, false);
  start_timeout();
  window_stack_pop(true);
}

// ---- adding by voice ----
#ifdef PBL_MICROPHONE
static void dictated(DictationSession *session, DictationSessionStatus status,
                     char *text, void *context) {
  if (status != DictationSessionStatusSuccess) return;  // the system shows its own errors

  DictionaryIterator *out;
  bool sent = false;
  if (app_message_outbox_begin(&out) == APP_MSG_OK) {
    dict_write_int32(out, MESSAGE_KEY_Type, ADD);
    dict_write_int32(out, MESSAGE_KEY_Gen, s_dictation_gen);
    dict_write_cstring(out, MESSAGE_KEY_Text, text);
    sent = app_message_outbox_send() == APP_MSG_OK;
  }
  s_notice = sent ? "Adding..." : "Not added. Try again";
  if (!sent) vibes_double_pulse();
  reload(&s_tasks);
}
#endif

static void up_long(ClickRecognizerRef recognizer, void *context) {
#ifdef PBL_MICROPHONE
  // gen is 0 while no list is loaded
  if (!s_dictation || !s_tasks.gen) {
    vibes_double_pulse();
    return;
  }
  s_dictation_gen = s_tasks.gen;
  dictation_session_start(s_dictation);
#endif
}

static void up_click(ClickRecognizerRef recognizer, void *context) {
  menu_layer_set_selected_next(s_tasks.menu, true, MenuRowAlignCenter, true);
}

static void down_click(ClickRecognizerRef recognizer, void *context) {
  menu_layer_set_selected_next(s_tasks.menu, false, MenuRowAlignCenter, true);
}

static void select_click(ClickRecognizerRef recognizer, void *context) {
  MenuIndex index = menu_layer_get_selected_index(s_tasks.menu);
  task_select(s_tasks.menu, &index, &s_tasks);
}

static void select_long(ClickRecognizerRef recognizer, void *context) {
  MenuIndex index = menu_layer_get_selected_index(s_tasks.menu);
  task_long_select(s_tasks.menu, &index, &s_tasks);
}

// The task screen handles its own buttons so that Up can also be held
static void task_clicks(void *context) {
  window_single_click_subscribe(BUTTON_ID_UP, up_click);
  window_long_click_subscribe(BUTTON_ID_UP, 500, up_long, NULL);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 100, down_click);
  window_single_click_subscribe(BUTTON_ID_SELECT, select_click);
  window_long_click_subscribe(BUTTON_ID_SELECT, 500, select_long, NULL);
}

static void insert_at_top(const char *text, int index) {
  int keep = s_tasks.count < MAX_ROWS ? s_tasks.count : MAX_ROWS - 1;
  memmove(&s_tasks.rows[1], &s_tasks.rows[0], keep * sizeof(Row));
  copy(s_tasks.rows[0].text, text, sizeof(s_tasks.rows[0].text));
  s_tasks.rows[0].index = index;
  s_tasks.rows[0].pending = false;
  s_tasks.count = keep + 1;
  s_tasks.total++;
  reload(&s_tasks);
  if (s_tasks.menu) {
    menu_layer_set_selected_index(s_tasks.menu, MenuIndex(0, 0), MenuRowAlignTop, false);
  }
}

static void list_long_select(MenuLayer *menu, MenuIndex *index, void *context) {
  if (!s_lists.count) return;
  if (!send_message(SET_DEFAULT, s_lists.gen, s_lists.rows[index->row].index)) vibes_double_pulse();
}

// ---- messages from the phone ----
static void remove_row(int at) {
  memmove(&s_tasks.rows[at], &s_tasks.rows[at + 1], (s_tasks.count - at - 1) * sizeof(Row));
  s_tasks.count--;
  s_tasks.total--;
  if (!s_tasks.count) {
    set_status(&s_tasks, s_tasks.total > 0 ? "Press Select to load more" : "All done!");
  } else {
    reload(&s_tasks);
  }
}

static void received(DictionaryIterator *in, void *context) {
  Tuple *type = dict_find(in, MESSAGE_KEY_Type);
  if (!type) return;
  Tuple *gen_t = dict_find(in, MESSAGE_KEY_Gen);
  Tuple *index_t = dict_find(in, MESSAGE_KEY_Index);
  Tuple *count_t = dict_find(in, MESSAGE_KEY_Count);
  Tuple *text_t = dict_find(in, MESSAGE_KEY_Text);
  int32_t gen = gen_t ? gen_t->value->int32 : 0;
  int index = index_t ? (int)index_t->value->int32 : 0;
  const char *text = text_t ? text_t->value->cstring : "";
  int kind = type->value->int32;

  switch (kind) {
    case BEGIN_TASKS:
    case BEGIN_LISTS: {
      List *list = kind == BEGIN_TASKS ? &s_tasks : &s_lists;
      if (kind == BEGIN_TASKS) {
        cancel_timeout();
        s_notice = NULL;
      }
      list->gen = gen;
      copy(list->title, text, sizeof(list->title));
      set_status(list, "Loading...");
      list->total = count_t ? count_t->value->int32 : 0;
      if (list->menu) {
        menu_layer_set_selected_index(list->menu, MenuIndex(0, 0), MenuRowAlignTop, false);
      }
      break;
    }
    case ITEM: {
      List *list = gen == s_tasks.gen ? &s_tasks : gen == s_lists.gen ? &s_lists : NULL;
      if (!list || list->count >= MAX_ROWS) break;
      Row *row = &list->rows[list->count++];
      copy(row->text, text, sizeof(row->text));
      row->index = index;
      row->pending = false;
      reload(list);
      break;
    }
    case END: {
      List *list = gen == s_tasks.gen ? &s_tasks : gen == s_lists.gen ? &s_lists : NULL;
      if (list && !list->count) set_status(list, "All done!");
      break;
    }
    case STATUS:
      if (index_t) {  // an error for the list picker
        set_status(&s_lists, text);
      } else {
        cancel_timeout();
        s_tasks.gen = 0;
        set_status(&s_tasks, text);
      }
      break;
    case ADDED:
      if (gen != s_tasks.gen) break;
      s_notice = NULL;
      insert_at_top(text, index);
      vibes_short_pulse();
      break;
    case ADD_FAIL:
      if (gen != s_tasks.gen) break;
      s_notice = "Not added. Try again";
      vibes_double_pulse();
      reload(&s_tasks);
      break;
    case DEFAULT_SET:
      snprintf(s_lists_notice, sizeof(s_lists_notice), "Default: %.30s", text);
      vibes_short_pulse();
      reload(&s_lists);
      break;
    case DONE_OK:
    case DONE_FAIL:
      if (gen != s_tasks.gen) break;
      for (int i = 0; i < s_tasks.count; i++) {
        if (s_tasks.rows[i].index != index) continue;
        if (kind == DONE_OK) {
          remove_row(i);
        } else {
          s_tasks.rows[i].pending = false;
          s_notice = "Not saved. Try again";
          vibes_double_pulse();
          reload(&s_tasks);
        }
        break;
      }
      break;
  }
}

static void send_failed(DictionaryIterator *out, AppMessageResult reason, void *context) {
  Tuple *type = dict_find(out, MESSAGE_KEY_Type);
  if (!type) return;
  if (type->value->int32 == COMPLETE) {
    Tuple *index = dict_find(out, MESSAGE_KEY_Index);
    for (int i = 0; index && i < s_tasks.count; i++) {
      if (s_tasks.rows[i].index == index->value->int32) s_tasks.rows[i].pending = false;
    }
    s_notice = "Not sent. Try again";
    vibes_double_pulse();
    reload(&s_tasks);
  } else if (type->value->int32 == ADD) {
    s_notice = "Not added. Try again";
    vibes_double_pulse();
    reload(&s_tasks);
  } else if (type->value->int32 == SET_DEFAULT) {
    copy(s_lists_notice, "Not saved. Try again", sizeof(s_lists_notice));
    vibes_double_pulse();
    reload(&s_lists);
  } else if (type->value->int32 == GET_LISTS) {
    set_status(&s_lists, "Phone not connected");
  } else {
    cancel_timeout();
    set_status(&s_tasks, "Phone not connected. Press Select to retry");
  }
}

// ---- windows ----
static void window_load(Window *window) {
  List *list = window_get_user_data(window);
  Layer *root = window_get_root_layer(window);
  list->menu = menu_layer_create(layer_get_bounds(root));
  menu_layer_set_callbacks(list->menu, list, (MenuLayerCallbacks) {
    .get_num_rows = num_rows,
    .get_header_height = header_height,
    .draw_header = draw_header,
    .get_cell_height = cell_height,
    .draw_row = draw_row,
    .select_click = list_select,
    .select_long_click = list == &s_lists ? list_long_select : NULL,
  });
#ifdef PBL_COLOR
  menu_layer_set_highlight_colors(list->menu, GColorCobaltBlue, GColorWhite);
#endif
  if (list == &s_tasks) {
    window_set_click_config_provider(window, task_clicks);
  } else {
    menu_layer_set_click_config_onto_window(list->menu, window);
  }
  layer_add_child(root, menu_layer_get_layer(list->menu));
}

static void window_unload(Window *window) {
  List *list = window_get_user_data(window);
  menu_layer_destroy(list->menu);
  list->menu = NULL;
}

static void list_create(List *list) {
  list->rows = malloc(MAX_ROWS * sizeof(Row));
  list->window = window_create();
  window_set_user_data(list->window, list);
  window_set_window_handlers(list->window, (WindowHandlers) {
    .load = window_load,
    .unload = window_unload,
  });
}

static void list_destroy(List *list) {
  window_destroy(list->window);
  free(list->rows);
}

int main(void) {
  list_create(&s_tasks);
  list_create(&s_lists);
  snprintf(s_tasks.title, sizeof(s_tasks.title), "TickTick");
  snprintf(s_lists.title, sizeof(s_lists.title), "Lists");
  set_status(&s_tasks, "Loading...");

  app_message_register_inbox_received(received);
  app_message_register_outbox_failed(send_failed);
  app_message_open(256, 256);
#ifdef PBL_MICROPHONE
  s_dictation = dictation_session_create(128, dictated, NULL);
#endif

  window_stack_push(s_tasks.window, true);
  start_timeout();
  app_event_loop();

  cancel_timeout();
#ifdef PBL_MICROPHONE
  if (s_dictation) dictation_session_destroy(s_dictation);
#endif
  list_destroy(&s_tasks);
  list_destroy(&s_lists);
}
