#include "gdl_fp.h"
#include "glide_api.h"

#define G_DRAW_COORD_X 0x8025824Cu
#define G_DRAW_COORD_Y 0x80258250u
#define G_DRAW_ORIGIN 0x80258254u
#define G_DRAW_PARAM_WORDS 0x80258228u
#define G_DRAW_COUNTER 0x80258294u
#define FN_GR_MAKE_ROOM 0x80105CF0u
#define GR_DRAW_FILE 0x801501C4u
#define GR_DRAW_LINE 100u

static void gr_draw_emit1(gaddr gc, uint32_t header, uint32_t value)
{
    gaddr fifo = GC(gc, 0x374u);
    GVAR(uint32_t, fifo) = header;
    GVAR(uint32_t, fifo + 4u) = value;
    GC(gc, 0x374u) = fifo + 8u;
    GC(gc, 0x37Cu) -= 8u;
}

/* 0x8010340c: emit a translated Glide vertex and configured parameters. */
void FUN_8010340c(gaddr vertex)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t stride = GC(gc, 4u);
    uint32_t parameter_words = GVAR(uint32_t, G_DRAW_PARAM_WORDS);
    uint32_t reserve_bytes = parameter_words +
        ((uint32_t)((int32_t)parameter_words >> 2) << 2);

    if ((int32_t)GC(gc, 0x37Cu) < (int32_t)reserve_bytes) {
        gdl_guest_regs make_room = {
            { reserve_bytes, GR_DRAW_FILE, GR_DRAW_LINE, 0u }
        };
        gdl_guest_call(FN_GR_MAKE_ROOM, &make_room);
    }

    float x_base = GVAR(float, vertex) + 12582912.0f;
    float y_base = GVAR(float, vertex + 4u) + 12582912.0f;
    float origin = GVAR(float, G_DRAW_ORIGIN);
    float x = x_base + origin;
    float y = y_base + origin;
    GVAR(float, G_DRAW_COORD_X) = x;
    uint32_t x_bits = GVAR(uint32_t, G_DRAW_COORD_X) << 4;
    GVAR(float, G_DRAW_COORD_Y) = y;
    uint32_t y_bits = GVAR(uint32_t, G_DRAW_COORD_Y) << 4;

    gr_draw_emit1(gc, 0x00010011u, x_bits);
    gr_draw_emit1(gc, 0x00010019u, y_bits);
    gr_draw_emit1(gc, 0x00010021u, x_bits);
    gr_draw_emit1(gc, 0x00010029u, y_bits - 8u);
    gr_draw_emit1(gc, 0x00010031u, x_bits - 8u);
    gr_draw_emit1(gc, 0x00010039u, y_bits - 8u);
    GVAR(uint32_t, G_DRAW_COUNTER) += 1u;

    gaddr layout = gc + 0x18u;
    uint32_t vertex_offset = GVAR(uint32_t, layout);
    while (vertex_offset != 0u) {
        uint32_t parameter_end = GVAR(uint32_t, layout + 4u);
        uint32_t count = (uint32_t)((int32_t)(parameter_end - stride) >> 2);
        uint32_t header = (count << 3) | 0x00010001u;
        gaddr fifo = GC(gc, 0x374u);
        GVAR(uint32_t, fifo) = header;
        uint32_t value = GVAR(uint32_t, vertex + vertex_offset);
        GVAR(uint32_t, fifo + 4u) = value;
        GC(gc, 0x374u) = fifo + 8u;
        GC(gc, 0x37Cu) -= 8u;
        layout += 8u;
        vertex_offset = GVAR(uint32_t, layout);
    }

    gr_draw_emit1(gc, 0x00010101u, 1u);
}

#define G_DRAW_RADIUS 0x80258240u
#define G_DRAW_SLOPE_SCALE 0x80258244u
#define G_DRAW_CONSTANT 0x8025823Cu
#define GR_DRAW_LINE_NO 0x146u

#define GR_DRAW_LINE_EMITF1(gc_, header_, value_) do { \
    gaddr line_fifo_f_ = GC((gc_), 0x374u); \
    GVAR(uint32_t, line_fifo_f_) = (header_); \
    GVAR(float, line_fifo_f_ + 4u) = (value_); \
    GC((gc_), 0x374u) = GC((gc_), 0x374u) + 8u; \
    GC((gc_), 0x37Cu) = GC((gc_), 0x37Cu) - 8u; \
} while (0)

#define GR_DRAW_LINE_EMIT1(gc_, header_, value_) do { \
    gaddr line_fifo_u_ = GC((gc_), 0x374u); \
    GVAR(uint32_t, line_fifo_u_) = (header_); \
    GVAR(uint32_t, line_fifo_u_ + 4u) = (value_); \
    GC((gc_), 0x374u) = GC((gc_), 0x374u) + 8u; \
    GC((gc_), 0x37Cu) = GC((gc_), 0x37Cu) - 8u; \
} while (0)

static uint32_t gr_draw_line_header(uint32_t endpoint, uint32_t stride,
                                    uint32_t bias)
{
    uint32_t base = stride - bias;
    uint32_t words = (uint32_t)((int32_t)(endpoint - base) >> 2);
    return (words << 3) | 0x00010001u;
}

static void gr_draw_emit_line_parameters(gaddr gc, gaddr first, gaddr second,
                                         uint32_t stride, float slope,
                                         int vertical, uint32_t vertex_offset)
{
    gaddr layout = gc + 0x18u;
    while (vertex_offset != 0u) {
        float first_value = GVAR(float, first + vertex_offset);
        uint32_t end0 = GVAR(uint32_t, layout + 4u);
        gaddr fifo = GC(gc, 0x374u);
        GVAR(float, fifo + 4u) = first_value;
        GVAR(uint32_t, fifo) = gr_draw_line_header(end0, stride, 0u);
        GC(gc, 0x374u) = GC(gc, 0x374u) + 8u;
        GC(gc, 0x37Cu) -= 8u;

        float second_value = GVAR(float, second + vertex_offset);
        float delta = second_value - first_value;
        end0 = GVAR(uint32_t, layout + 4u);
        uint32_t second_header = gr_draw_line_header(end0, stride, 0x20u);
        if (vertical) {
            fifo = GC(gc, 0x374u);
            GR_DRAW_LINE_EMITF1(gc, second_header,
                                GVAR(float, G_DRAW_CONSTANT));
        } else {
            float interpolated = delta * slope;
            GR_DRAW_LINE_EMITF1(gc, second_header, interpolated);
        }

        layout += 8u;
        vertex_offset = GVAR(uint32_t, layout);
        uint32_t end1 = GVAR(uint32_t, layout + 4u);
        uint32_t third_header = gr_draw_line_header(end1, stride, 0x40u);
        if (vertical) {
            float interpolated = delta * slope;
            GR_DRAW_LINE_EMITF1(gc, third_header, interpolated);
        } else {
            fifo = GC(gc, 0x374u);
            GVAR(uint32_t, fifo) = third_header;
            GVAR(float, fifo + 4u) = GVAR(float, G_DRAW_CONSTANT);
            GC(gc, 0x374u) = GC(gc, 0x374u) + 8u;
            GC(gc, 0x37Cu) -= 8u;
        }
    }
}

/* 0x80103654: emit the line strip for two configured Glide vertices. */
void FUN_80103654(gaddr parameter1, gaddr parameter2)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t stride = GC(gc, 4u);
    gaddr first = parameter1;
    gaddr second = parameter2;

    float delta_y = GVAR(float, second + 4u) - GVAR(float, first + 4u);
    GVAR(float, G_DRAW_COORD_Y) = delta_y;
    uint32_t delta_y_bits = GVAR(uint32_t, G_DRAW_COORD_Y);
    if ((int32_t)delta_y_bits < 0) {
        gaddr swap = first;
        first = second;
        second = swap;
        delta_y_bits ^= 0x80000000u;
        GVAR(uint32_t, G_DRAW_COORD_Y) = delta_y_bits;
    }

    float delta_x = GVAR(float, second) - GVAR(float, first);
    GVAR(float, G_DRAW_COORD_X) = delta_x;
    uint32_t delta_x_bits = GVAR(uint32_t, G_DRAW_COORD_X);
    uint32_t abs_x_bits = delta_x_bits;
    if ((int32_t)abs_x_bits < 0)
        abs_x_bits ^= 0x80000000u;
    uint32_t abs_y_bits = GVAR(uint32_t, G_DRAW_COORD_Y);
    int vertical = (int32_t)abs_x_bits < (int32_t)abs_y_bits;

    if (vertical || abs_x_bits != 0u) {
        uint32_t parameter_words = GVAR(uint32_t, G_DRAW_PARAM_WORDS);
        uint32_t plus12 = parameter_words + 0xCu;
        uint32_t rounded = (uint32_t)((int32_t)plus12 >> 2) << 2;
        uint32_t reserve_bytes = parameter_words + rounded + 0xCu;
        if ((int32_t)GC(gc, 0x37Cu) < (int32_t)reserve_bytes) {
            gdl_guest_regs make_room = {
                { reserve_bytes, GR_DRAW_FILE, GR_DRAW_LINE_NO, 0u }
            };
            gdl_guest_call(FN_GR_MAKE_ROOM, &make_room);
        }

        if (vertical) {
            float slope = GVAR(float, G_DRAW_SLOPE_SCALE) /
                          GVAR(float, G_DRAW_COORD_Y);
            GR_DRAW_LINE_EMITF1(gc, 0x00010119u, GVAR(float, first + 4u));
            float second_y = GVAR(float, second + 4u);
            GR_DRAW_LINE_EMITF1(gc, 0x00010129u, second_y);
            GR_DRAW_LINE_EMITF1(gc, 0x00010139u, second_y);
            GR_DRAW_LINE_EMITF1(gc, 0x00010111u,
                                GVAR(float, first) - GVAR(float, G_DRAW_RADIUS));
            float end_x = GVAR(float, second);
            GR_DRAW_LINE_EMITF1(gc, 0x00010121u,
                                end_x - GVAR(float, G_DRAW_RADIUS));
            uint32_t first_vertex_offset = GVAR(uint32_t, gc + 0x18u);
            GR_DRAW_LINE_EMITF1(gc, 0x00010131u,
                                end_x + GVAR(float, G_DRAW_RADIUS));

            gr_draw_emit_line_parameters(gc, first, second, stride, slope, 1,
                                         first_vertex_offset);
            GR_DRAW_LINE_EMIT1(gc, 0x00010101u, 0xFFFFFFFFu);
            GR_DRAW_LINE_EMITF1(gc, 0x00010121u,
                                GVAR(float, first) + GVAR(float, G_DRAW_RADIUS));
            GR_DRAW_LINE_EMITF1(gc, 0x00010129u, GVAR(float, first + 4u));
            GR_DRAW_LINE_EMIT1(gc, 0x00010101u, 1u);
        } else {
            float slope = GVAR(float, G_DRAW_SLOPE_SCALE) /
                          GVAR(float, G_DRAW_COORD_X);
            GR_DRAW_LINE_EMITF1(gc, 0x00010111u, GVAR(float, first));
            float second_x = GVAR(float, second);
            GR_DRAW_LINE_EMITF1(gc, 0x00010121u, second_x);
            GR_DRAW_LINE_EMITF1(gc, 0x00010131u, second_x);
            GR_DRAW_LINE_EMITF1(gc, 0x00010119u,
                                GVAR(float, first + 4u) - GVAR(float, G_DRAW_RADIUS));
            float end_y = GVAR(float, second + 4u);
            GR_DRAW_LINE_EMITF1(gc, 0x00010129u,
                                end_y - GVAR(float, G_DRAW_RADIUS));
            uint32_t first_vertex_offset = GVAR(uint32_t, gc + 0x18u);
            GR_DRAW_LINE_EMITF1(gc, 0x00010139u,
                                end_y + GVAR(float, G_DRAW_RADIUS));

            gr_draw_emit_line_parameters(gc, first, second, stride, slope, 0,
                                         first_vertex_offset);
            GR_DRAW_LINE_EMIT1(gc, 0x00010201u, GVAR(uint32_t, G_DRAW_COORD_X));
            GR_DRAW_LINE_EMITF1(gc, 0x00010121u, GVAR(float, first));
            GR_DRAW_LINE_EMITF1(gc, 0x00010129u,
                                GVAR(float, first + 4u) + GVAR(float, G_DRAW_RADIUS));
            GR_DRAW_LINE_EMITF1(gc, 0x00010201u, -GVAR(float, G_DRAW_COORD_X));
        }
    }

    GVAR(uint32_t, G_DRAW_COUNTER + 4u) += 1u;
}


/* 0x80103d08 forwards the three vertex pointers to the internal line rasterizer. */
void FUN_80103d08(gaddr vertex0, gaddr vertex1, gaddr vertex2)
{
    gdl_guest_regs call = {{ vertex0, vertex1, vertex2, 0u }};
    gdl_guest_call(0x8010759Cu, &call);
}

static gaddr gr_draw_vertex_pointer(gaddr vertex_base, int32_t index)
{
    return vertex_base + (uint32_t)index * 0x3Cu;
}

static int32_t gr_draw_rasterizer_v0(gaddr center, gaddr first, gaddr second)
{
    gdl_guest_regs call = {{ center, first, second, 0u }};
    gdl_guest_call(0x8010759Cu, &call);
    return (int32_t)call.v0;
}

/* 0x80103d24 emits a polygon fan, using rasterizer v0 to choose its early path. */
void FUN_80103d24(int32_t vertex_count, gaddr indices, gaddr vertex_base)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t index = 1;
    int32_t end = (int32_t)((uint32_t)vertex_count - 1u);
    int32_t center_index = GVAR(int32_t, indices);
    gaddr center = gr_draw_vertex_pointer(vertex_base, center_index);

    if (index < end) {
        for (;;) {
            int32_t first_index = GVAR(int32_t, indices + (uint32_t)index * 4u);
            int32_t second_index = GVAR(int32_t, indices + ((uint32_t)index + 1u) * 4u);
            int32_t result = gr_draw_rasterizer_v0(
                center, gr_draw_vertex_pointer(vertex_base, first_index),
                gr_draw_vertex_pointer(vertex_base, second_index));
            index = (int32_t)((uint32_t)index + 1u);
            if (result > 0)
                break;
            if (result < 0)
                return;
            if (index < end)
                continue;
            index = (int32_t)((uint32_t)index + 1u);
            break;
        }
    } else {
        index = (int32_t)((uint32_t)index + 1u);
    }

    if (index < end) {
        gaddr current = indices + (uint32_t)index * 4u;
        do {
            int32_t first_index = GVAR(int32_t, current);
            int32_t second_index = GVAR(int32_t, current + 4u);
            current += 4u;
            index = (int32_t)((uint32_t)index + 1u);
            (void)gr_draw_rasterizer_v0(
                center, gr_draw_vertex_pointer(vertex_base, first_index),
                gr_draw_vertex_pointer(vertex_base, second_index));
        } while (index < end);
    }
}

/* 0x80103e50 walks consecutive vertices, using signed rasterizer v0 for early exit. */
void FUN_80103e50(int32_t vertex_count, gaddr vertex_base)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t index = 1;
    int32_t end = (int32_t)((uint32_t)vertex_count - 1u);
    uint32_t second_offset = 0x78u;
    gaddr center = vertex_base;
    gaddr first = vertex_base + 0x3Cu;

    if (index < end) {
        for (;;) {
            int32_t result = gr_draw_rasterizer_v0(center, first, vertex_base + second_offset);
            if (result > 0) {
                index = (int32_t)((uint32_t)index + 1u);
                break;
            }
            second_offset += 0x3Cu;
            if (result < 0)
                return;
            index = (int32_t)((uint32_t)index + 1u);
            if (index < end) {
                first += 0x3Cu;
                continue;
            }
            index = (int32_t)((uint32_t)index + 1u);
            break;
        }
    } else {
        index = (int32_t)((uint32_t)index + 1u);
    }

    if (index < end) {
        uint32_t first_offset = (uint32_t)index * 0x3Cu;
        gaddr fan_first = vertex_base + first_offset;
        gaddr fan_second = fan_first + 0x3Cu;
        do {
            (void)gr_draw_rasterizer_v0(center, fan_first, fan_second);
            fan_second += 0x3Cu;
            index = (int32_t)((uint32_t)index + 1u);
            fan_first += 0x3Cu;
        } while (index < end);
    }
}

/* 0x80103f40 walks the index table and delegates each triangle to 80103d08. */
void FUN_80103f40(int64_t vertex_count, gaddr indices, gaddr vertex_base)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t index = 1;
    int32_t end;

    if (vertex_count <= 0)
        return;
    end = (int32_t)((uint32_t)vertex_count - 1u);
    if (index < end) {
        gaddr current = indices + 4u;
        do {
            int32_t next_index = GVAR(int32_t, current);
            int32_t after_index = GVAR(int32_t, current + 4u);
            int32_t center_index = GVAR(int32_t, indices);
            current += 4u;
            index = (int32_t)((uint32_t)index + 1u);
            FUN_80103d08(
                vertex_base + (uint32_t)center_index * 0x3Cu,
                vertex_base + (uint32_t)next_index * 0x3Cu,
                vertex_base + (uint32_t)after_index * 0x3Cu);
        } while (index < end);
    }
}

/* 0x80103ff4 emits a consecutive triangle strip through the 80103d08 wrapper. */
void FUN_80103ff4(int64_t vertex_count, gaddr vertex_base)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t index = 1;
    int32_t end;
    uint32_t second_offset = 0x78u;

    if (vertex_count <= 0)
        return;
    end = (int32_t)((uint32_t)vertex_count - 1u);
    if (index < end) {
        gaddr first = vertex_base + 0x3Cu;
        for (;;) {
            int more;
            FUN_80103d08(vertex_base, first, vertex_base + second_offset);
            second_offset += 0x3Cu;
            index = (int32_t)((uint32_t)index + 1u);
            more = index < end;
            first += 0x3Cu;
            if (!more)
                break;
        }
    }
}

/* 0x80104078: preserve the raw FIFO reloads around each post-header payload load. */
static void gr_draw_04078_emit(gaddr gc, uint32_t header, gaddr source, int has_source)
{
    gaddr fifo = GC(gc, GC_FIFO_PTR);
    GVAR(uint32_t, fifo) = header;
    uint32_t value = has_source ? GVAR(uint32_t, source) : 0u;
    GVAR(uint32_t, fifo + 4u) = value;
    uint32_t next_fifo = GC(gc, GC_FIFO_PTR);
    uint32_t room = GC(gc, GC_FIFO_ROOM);
    GC(gc, GC_FIFO_PTR) = next_fifo + 8u;
    GC(gc, GC_FIFO_ROOM) = room - 8u;
}

void FUN_80104078(int64_t param)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    if (param != 0) {
        if (GCI(gc, GC_FIFO_ROOM) < 0x48) {
            gdl_guest_regs make_room = {{ 0x48u, 0x801501C4u, 0x423u, 0u }};
            gdl_guest_call(FN_GR_MAKE_ROOM, &make_room);
        }

        gr_draw_04078_emit(gc, 0x00010141u, gc + 0x348u, 1);
        gr_draw_04078_emit(gc, 0x00010149u, gc + 0x34Cu, 1);
        gr_draw_04078_emit(gc, 0x00010151u, gc + 0x350u, 1);
        gr_draw_04078_emit(gc, 0x00010081u, 0u, 0);
        gr_draw_04078_emit(gc, 0x000100C1u, 0u, 0);
        gr_draw_04078_emit(gc, 0x00010089u, 0u, 0);
        gr_draw_04078_emit(gc, 0x000100C9u, 0u, 0);
        gr_draw_04078_emit(gc, 0x00010091u, 0u, 0);
        gr_draw_04078_emit(gc, 0x000100D1u, 0u, 0);
    }
    GC(gc, 0x308u) = (uint32_t)param;
}
