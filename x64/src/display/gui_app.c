#include "gui_app.h"
#include "heap.h"
#include "irqflags.h"
#include "vmm.h"            /* copy_from_user */

#define E_NODEV   19
#define E_INVAL   22
#define E_BADF     9
#define E_MFILE   24
#define E_NOMEM   12
#define E_FAULT   14

static gui_app_t apps[GUI_MAX_APPS];
static int available, screen_w, screen_h, next_gen = 1;

static void copy_title(char *dst, const char *src) {
    int i = 0;
    if (src) for (; i < GUI_TITLE_MAX - 1 && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

void gui_app_set_available(int on, int w, int h) {
    uintptr_t f = irq_save();
    available = on; screen_w = w; screen_h = h;
    irq_restore(f);
}
int gui_app_is_available(void) { return available; }
gui_app_t *gui_app_slot(int slot) { return (slot >= 0 && slot < GUI_MAX_APPS) ? &apps[slot] : 0; }

/* Must be called with interrupts off. Returns the slot for a handle the caller owns, or -1. */
static int check_handle(int pid, long handle, int allow_closing) {
    int slot = (int)(handle & 0xFF) - 1;
    if (slot < 0 || slot >= GUI_MAX_APPS) return -1;
    gui_app_t *a = &apps[slot];
    if (a->state == GUI_SLOT_FREE || a->gen != (int)(handle >> 8) || a->owner != pid) return -1;
    if (a->state == GUI_SLOT_CLOSING && !allow_closing) return -1;
    return slot;
}

long gui_app_create(int pid, int w, int h, int flags, const char *title) {
    (void)flags;
    if (!available) return -E_NODEV;
    if (w < 32 || h < 24 || w > screen_w || h > screen_h || (long)w * h * 4 > 4L * 1024 * 1024) return -E_INVAL;

    uint32_t *px = (uint32_t *)kmalloc((size_t)w * (size_t)h * 4);
    if (!px) return -E_NOMEM;
    for (long i = 0; i < (long)w * h; i++) px[i] = 0xF2F2F2;

    uintptr_t f = irq_save();
    int slot = -1, mine = 0;
    for (int i = 0; i < GUI_MAX_APPS; i++) {
        if (apps[i].state == GUI_SLOT_FREE) { if (slot < 0) slot = i; }
        else if (apps[i].owner == pid) mine++;
    }
    if (slot < 0 || mine >= 4) { irq_restore(f); kfree(px); return -E_MFILE; }
    gui_app_t *a = &apps[slot];
    a->state = GUI_SLOT_NEW;
    a->owner = pid;
    a->gen = next_gen++;
    if (next_gen > 0x7FFFFF) next_gen = 1;
    a->w = w; a->h = h; a->pixels = px;
    copy_title(a->title, title);
    a->title_changed = 0; a->focused = 0; a->busy = 0;
    a->dirty = 1; a->dx0 = 0; a->dy0 = 0; a->dx1 = w; a->dy1 = h;
    a->qhead = a->qtail = 0;
    long handle = ((long)a->gen << 8) | (long)(slot + 1);
    irq_restore(f);
    return handle;
}

long gui_app_close(int pid, long handle) {
    uintptr_t f = irq_save();
    int slot = check_handle(pid, handle, 1);
    if (slot < 0) { irq_restore(f); return -E_BADF; }
    if (apps[slot].state != GUI_SLOT_CLOSING) apps[slot].state = GUI_SLOT_CLOSING;       /* the desktop takes the window down */
    irq_restore(f);
    return 0;
}

long gui_app_present(int pid, long handle, uint64_t user_pixels, long stride_bytes, const gui_rect_t *rect) {
    uintptr_t f = irq_save();
    int slot = check_handle(pid, handle, 0);
    if (slot < 0) { irq_restore(f); return -E_BADF; }
    gui_app_t *a = &apps[slot];
    a->busy++;                                     /* the slot cannot be freed while we copy */
    uint32_t *px = a->pixels;
    int w = a->w, h = a->h;
    irq_restore(f);

    int x0 = 0, y0 = 0, x1 = w, y1 = h;
    if (rect) { x0 = rect->x; y0 = rect->y; x1 = rect->x + rect->w; y1 = rect->y + rect->h; }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    long result = 0;
    if (stride_bytes < (long)x1 * 4) result = -E_INVAL;                  /* a row must hold at least the pixels we read */
    if (x1 > x0 && y1 > y0 && result == 0) {
        for (int y = y0; y < y1; y++) {
            uint64_t src = user_pixels + (uint64_t)y * (uint64_t)stride_bytes + (uint64_t)x0 * 4;
            if (copy_from_user(px + (size_t)y * (size_t)w + (size_t)x0, src, (size_t)(x1 - x0) * 4) != 0) { result = -E_FAULT; break; }
        }
    }

    f = irq_save();
    a->busy--;
    if (result == 0 && x1 > x0 && y1 > y0 && (a->state == GUI_SLOT_NEW || a->state == GUI_SLOT_ACTIVE)) {
        if (!a->dirty) { a->dx0 = x0; a->dy0 = y0; a->dx1 = x1; a->dy1 = y1; a->dirty = 1; }
        else {
            if (x0 < a->dx0) a->dx0 = x0;
            if (y0 < a->dy0) a->dy0 = y0;
            if (x1 > a->dx1) a->dx1 = x1;
            if (y1 > a->dy1) a->dy1 = y1;
        }
    }
    irq_restore(f);
    return result;
}

long gui_app_set_title(int pid, long handle, const char *title) {
    uintptr_t f = irq_save();
    int slot = check_handle(pid, handle, 0);
    if (slot < 0) { irq_restore(f); return -E_BADF; }
    copy_title(apps[slot].title, title);
    apps[slot].title_changed = 1;
    irq_restore(f);
    return 0;
}

long gui_app_poll_event(int pid, long handle, gui_event_t *out) {
    uintptr_t f = irq_save();
    int slot = check_handle(pid, handle, 0);
    if (slot < 0) { irq_restore(f); return -E_BADF; }
    gui_app_t *a = &apps[slot];
    long r = 0;
    if (a->qhead != a->qtail) {
        *out = a->queue[a->qhead];
        a->qhead = (a->qhead + 1) % GUI_QUEUE_LEN;
        r = 1;
    }
    irq_restore(f);
    return r;
}

long gui_app_info(int pid, long handle, int32_t out[8]) {
    uintptr_t f = irq_save();
    int slot = check_handle(pid, handle, 0);
    if (slot < 0) { irq_restore(f); return -E_BADF; }
    out[0] = apps[slot].w; out[1] = apps[slot].h; out[2] = apps[slot].focused;
    out[3] = screen_w; out[4] = screen_h; out[5] = out[6] = out[7] = 0;
    irq_restore(f);
    return 0;
}

/* ---- desktop side ---- */

void gui_app_adopt(int slot) {
    uintptr_t f = irq_save();
    if (apps[slot].state == GUI_SLOT_NEW) apps[slot].state = GUI_SLOT_ACTIVE;
    irq_restore(f);
}

void gui_app_mark_closing(int slot) {
    uintptr_t f = irq_save();
    if (apps[slot].state != GUI_SLOT_FREE) apps[slot].state = GUI_SLOT_CLOSING;
    irq_restore(f);
}

int gui_app_reap(int slot) {
    uintptr_t f = irq_save();
    gui_app_t *a = &apps[slot];
    if (a->state != GUI_SLOT_CLOSING || a->busy) { irq_restore(f); return 0; }
    uint32_t *px = a->pixels;
    a->pixels = 0;
    a->state = GUI_SLOT_FREE;
    a->owner = 0;
    irq_restore(f);
    if (px) kfree(px);
    return 1;
}

void gui_app_post(int slot, const gui_event_t *ev) {
    uintptr_t f = irq_save();
    gui_app_t *a = &apps[slot];
    if (a->state == GUI_SLOT_NEW || a->state == GUI_SLOT_ACTIVE) {
        int next = (a->qtail + 1) % GUI_QUEUE_LEN;
        if (next == a->qhead) {                                   /* full */
            if (ev->type == GUI_EV_MOUSE_MOVE) { irq_restore(f); return; }
            a->qhead = (a->qhead + 1) % GUI_QUEUE_LEN;            /* drop the oldest event */
        }
        a->queue[a->qtail] = *ev;
        a->qtail = next;
    }
    irq_restore(f);
}

int gui_app_take_dirty(int slot, gui_rect_t *r) {
    uintptr_t f = irq_save();
    gui_app_t *a = &apps[slot];
    int d = a->dirty;
    if (d) {
        r->x = a->dx0; r->y = a->dy0; r->w = a->dx1 - a->dx0; r->h = a->dy1 - a->dy0;
        a->dirty = 0;
    }
    irq_restore(f);
    return d;
}

int gui_app_take_title(int slot, char *out, int cap) {
    uintptr_t f = irq_save();
    gui_app_t *a = &apps[slot];
    int c = a->title_changed;
    if (c) {
        int i = 0;
        for (; i < cap - 1 && a->title[i]; i++) out[i] = a->title[i];
        out[i] = 0;
        a->title_changed = 0;
    }
    irq_restore(f);
    return c;
}

void gui_app_set_focused(int slot, int focused) {
    uintptr_t f = irq_save();
    apps[slot].focused = focused;
    irq_restore(f);
}
