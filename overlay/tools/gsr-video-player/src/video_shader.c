#include "video_shader.h"

#include <GL/gl.h>
#include <GL/glext.h>

#include <stdio.h>

static const char *VERTEX_SHADER_SOURCE =
    "#version 130\n"
    "in vec2 a_pos;\n"
    "in vec2 a_uv;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "    v_uv = a_uv;\n"
    "}\n";

static const char *FRAGMENT_SHADER_SOURCE =
    "#version 130\n"
    "in vec2 v_uv;\n"
    "out vec4 o_color;\n"
    "uniform sampler2D u_plane0;\n"
    "uniform sampler2D u_plane1;\n"
    "uniform sampler2D u_plane2;\n"
    "uniform int u_plane_layout;\n"
    "uniform mat3 u_yuv_to_rgb;\n"
    "uniform vec3 u_yuv_offset;\n"
    "uniform vec4 u_sample_region;\n"
    "uniform int u_transfer;\n"
    "uniform float u_hdr_peak_nits;\n"
    "uniform vec3 u_tone_knee;\n"
    "uniform vec3 u_tone_shape;\n"
    "uniform float u_tone_max_pq;\n"
    "uniform float u_output_peak_nits;\n"
    "uniform float u_saturation;\n"
    "\n"
    "const int PLANE_LAYOUT_PLANAR = 1;\n"
    "const int PLANE_LAYOUT_PACKED = 2;\n"
    "const int TRANSFER_PQ = 1;\n"
    "const int TRANSFER_HLG = 2;\n"
    "const vec3 BT2020_LUMA = vec3(0.2627, 0.6780, 0.0593);\n"
    "const mat3 BT2020_TO_BT709 = mat3(\n"
    "     1.660491, -0.124550, -0.018151,\n"
    "    -0.587641,  1.132900, -0.100579,\n"
    "    -0.072850, -0.008349,  1.118730);\n"
    "\n"
    "const float PQ_M1 = 0.1593017578125;\n"
    "const float PQ_M2 = 78.84375;\n"
    "const float PQ_C1 = 0.8359375;\n"
    "const float PQ_C2 = 18.8515625;\n"
    "const float PQ_C3 = 18.6875;\n"
    "\n"
    "const float DITHER_ALPHA = 4.0 / 1023.0;\n"
    "\n"
    "uvec3 pcg3d_hash(uvec3 v) {\n"
    "    v = v * 1664525u + 1013904223u;\n"
    "    v.x += v.y * v.z;\n"
    "    v.y += v.z * v.x;\n"
    "    v.z += v.x * v.y;\n"
    "    v ^= v >> 16u;\n"
    "    v.x += v.y * v.z;\n"
    "    v.y += v.z * v.x;\n"
    "    v.z += v.x * v.y;\n"
    "    return v;\n"
    "}\n"
    "vec3 random_color(vec2 pixel) {\n"
    "    return vec3(pcg3d_hash(uvec3(pixel, 0.0)) >> 8u) / 16777215.0;\n"
    "}\n"
    "vec3 dither(vec3 rgb) {\n"
    "    return mix(rgb, random_color(gl_FragCoord.xy), DITHER_ALPHA);\n"
    "}\n"
    "\n"
    "vec3 pq_to_nits(vec3 e) {\n"
    "    vec3 p = pow(clamp(e, 0.0, 1.0), vec3(1.0 / PQ_M2));\n"
    "    return 10000.0 * pow(max(p - PQ_C1, 0.0) / max(PQ_C2 - PQ_C3 * p, 1e-8), vec3(1.0 / PQ_M1));\n"
    "}\n"
    "vec3 nits_to_pq(vec3 nits) {\n"
    "    vec3 y = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(PQ_M1));\n"
    "    return pow((PQ_C1 + PQ_C2 * y) / (1.0 + PQ_C3 * y), vec3(PQ_M2));\n"
    "}\n"
    "vec3 hlg_to_pq(vec3 e) {\n"
    "    const float a = 0.17883277, b = 0.28466892, c = 0.55991073;\n"
    "    vec3 scene = mix(e * e / 3.0, (exp((e - c) / a) + b) / 12.0, step(0.5, e));\n"
    "    float luma = max(dot(scene, BT2020_LUMA), 1e-6);\n"
    "    return nits_to_pq(u_hdr_peak_nits * scene * pow(luma, 0.2));\n"
    "}\n"
    "vec3 tone_curve(vec3 pq) {\n"
    "    vec3 x = pq - u_tone_knee.x;\n"
    "    vec3 above_knee = ((u_tone_shape.y * x + u_tone_shape.z) * x + u_tone_knee.z) * x;\n"
    "    vec3 below_knee = (u_tone_shape.x * x + u_tone_knee.z) * x;\n"
    "    return mix(below_knee, above_knee, greaterThan(x, vec3(0.0))) + u_tone_knee.y;\n"
    "}\n"
    "vec3 linear_to_srgb(vec3 v) {\n"
    "    return mix(1.055 * pow(v, vec3(1.0 / 2.4)) - 0.055, v * 12.92, lessThanEqual(v, vec3(0.0031308)));\n"
    "}\n"
    "vec3 hdr_to_sdr(vec3 rgb) {\n"
    "    rgb = clamp(rgb, 0.0, 1.0);\n"
    "    vec3 pq = u_transfer == TRANSFER_HLG ? hlg_to_pq(rgb) : rgb;\n"
    "    vec3 mapped_pq = clamp(tone_curve(pq), 0.0, u_tone_max_pq);\n"
    "    vec3 linear_bt2020 = clamp(pq_to_nits(mapped_pq) / u_output_peak_nits, 0.0, 1.0);\n"
    "    vec3 saturated = mix(vec3(dot(linear_bt2020, BT2020_LUMA)), linear_bt2020, u_saturation);\n"
    "    return linear_to_srgb(clamp(BT2020_TO_BT709 * saturated, 0.0, 1.0));\n"
    "}\n"
    "\n"
    "vec3 sample_yuv(vec2 uv) {\n"
    "    vec4 plane0 = texture(u_plane0, uv);\n"
    "    if (u_plane_layout == PLANE_LAYOUT_PACKED)\n"
    "        return plane0.rgb;\n"
    "    if (u_plane_layout == PLANE_LAYOUT_PLANAR)\n"
    "        return vec3(plane0.r, texture(u_plane1, uv).r, texture(u_plane2, uv).r);\n"
    "    return vec3(plane0.r, texture(u_plane1, uv).rg);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "    vec2 uv = mix(u_sample_region.xy, u_sample_region.zw, v_uv);\n"
    "    vec3 rgb = u_yuv_to_rgb * (sample_yuv(uv) - u_yuv_offset);\n"
    "    if (u_transfer == TRANSFER_PQ || u_transfer == TRANSFER_HLG)\n"
    "        rgb = hdr_to_sdr(rgb);\n"
    "    o_color = vec4(dither(rgb), 1.0);\n"
    "}\n";

static unsigned int compile_shader(unsigned int type, const char *source) {
    unsigned int shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);

    int compiled = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) {
        char log[2048] = {0};
        glGetShaderInfoLog(shader, sizeof(log) - 1, NULL, log);
        fprintf(stderr, "shader compile failed (%s): %s\n", type == GL_VERTEX_SHADER ? "vertex" : "fragment", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static unsigned int build_program(const char *vertex_source, const char *fragment_source) {
    unsigned int vertex_shader = compile_shader(GL_VERTEX_SHADER, vertex_source);
    if (!vertex_shader)
        return 0;

    unsigned int fragment_shader = compile_shader(GL_FRAGMENT_SHADER, fragment_source);
    if (!fragment_shader) {
        glDeleteShader(vertex_shader);
        return 0;
    }

    unsigned int program = glCreateProgram();
    glAttachShader(program, vertex_shader);
    glAttachShader(program, fragment_shader);
    glLinkProgram(program);
    glDeleteShader(vertex_shader);
    glDeleteShader(fragment_shader);

    int linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[2048] = {0};
        glGetProgramInfoLog(program, sizeof(log) - 1, NULL, log);
        fprintf(stderr, "program link failed: %s\n", log);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

static unsigned int create_quad(void) {
    const float top_row_first_position_and_uv[] = {
        -1.0f, -1.0f,  0.0f, 0.0f,
         1.0f, -1.0f,  1.0f, 0.0f,
        -1.0f,  1.0f,  0.0f, 1.0f,
         1.0f,  1.0f,  1.0f, 1.0f,
    };
    unsigned int vbo = 0;
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(top_row_first_position_and_uv), top_row_first_position_and_uv, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return vbo;
}

bool video_shader_init(video_shader *self) {
    self->program = build_program(VERTEX_SHADER_SOURCE, FRAGMENT_SHADER_SOURCE);
    if (!self->program)
        return false;

    self->attr_pos = glGetAttribLocation(self->program, "a_pos");
    self->attr_uv  = glGetAttribLocation(self->program, "a_uv");
    self->uniforms = (video_shader_uniforms){
        .planes        = {
            glGetUniformLocation(self->program, "u_plane0"),
            glGetUniformLocation(self->program, "u_plane1"),
            glGetUniformLocation(self->program, "u_plane2"),
        },
        .plane_layout  = glGetUniformLocation(self->program, "u_plane_layout"),
        .yuv_to_rgb    = glGetUniformLocation(self->program, "u_yuv_to_rgb"),
        .yuv_offset    = glGetUniformLocation(self->program, "u_yuv_offset"),
        .sample_region = glGetUniformLocation(self->program, "u_sample_region"),
        .hdr_to_sdr    = {
            .transfer     = glGetUniformLocation(self->program, "u_transfer"),
            .peak_nits    = glGetUniformLocation(self->program, "u_hdr_peak_nits"),
            .tone_mapping = {
                .knee             = glGetUniformLocation(self->program, "u_tone_knee"),
                .shape            = glGetUniformLocation(self->program, "u_tone_shape"),
                .max_pq           = glGetUniformLocation(self->program, "u_tone_max_pq"),
                .output_peak_nits = glGetUniformLocation(self->program, "u_output_peak_nits"),
                .saturation       = glGetUniformLocation(self->program, "u_saturation"),
            },
        },
    };

    self->quad_vbo = create_quad();
    return true;
}

void video_shader_deinit(video_shader *self) {
    glDeleteProgram(self->program);
    glDeleteBuffers(1, &self->quad_vbo);
    self->program = 0;
    self->quad_vbo = 0;
}

static void set_tone_mapping_uniforms(const tone_mapping_uniforms *uniforms, const tone_mapping *tone_mapping) {
    glUniform3fv(uniforms->knee, 1, tone_mapping->curve.knee);
    glUniform3fv(uniforms->shape, 1, tone_mapping->curve.shape);
    glUniform1f(uniforms->max_pq, tone_mapping->max_pq);
    glUniform1f(uniforms->output_peak_nits, tone_mapping->output_peak_nits);
    glUniform1f(uniforms->saturation, tone_mapping->saturation);
}

static void set_hdr_to_sdr_uniforms(const hdr_to_sdr_uniforms *uniforms, const hdr_to_sdr *hdr_to_sdr) {
    glUniform1i(uniforms->transfer, hdr_to_sdr->transfer);
    glUniform1f(uniforms->peak_nits, hdr_to_sdr->peak_nits);
    set_tone_mapping_uniforms(&uniforms->tone_mapping, &hdr_to_sdr->tone_mapping);
}

static void set_uniforms(const video_shader_uniforms *uniforms, const video_shader_params *params) {
    for (int i = 0; i < FRAME_LAYOUT_MAX_PLANES; i++)
        glUniform1i(uniforms->planes[i], i);
    glUniform1i(uniforms->plane_layout, params->plane_layout);
    glUniformMatrix3fv(uniforms->yuv_to_rgb, 1, GL_FALSE, params->yuv_to_rgb);
    glUniform3f(uniforms->yuv_offset, params->yuv_offset[0], params->yuv_offset[1], params->yuv_offset[2]);
    glUniform4f(uniforms->sample_region, params->sample_region.left, params->sample_region.top,
                params->sample_region.right, params->sample_region.bottom);
    set_hdr_to_sdr_uniforms(&uniforms->hdr_to_sdr, &params->hdr_to_sdr);
}

static void bind_textures(const unsigned int textures[FRAME_LAYOUT_MAX_PLANES]) {
    for (int i = 0; i < FRAME_LAYOUT_MAX_PLANES; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, textures[i]);
    }
    glActiveTexture(GL_TEXTURE0);
}

static void draw_quad(const video_shader *self) {
    const int stride = 4 * sizeof(float);
    glBindBuffer(GL_ARRAY_BUFFER, self->quad_vbo);
    glEnableVertexAttribArray((unsigned int)self->attr_pos);
    glEnableVertexAttribArray((unsigned int)self->attr_uv);
    glVertexAttribPointer((unsigned int)self->attr_pos, 2, GL_FLOAT, GL_FALSE, stride, (const void*)0);
    glVertexAttribPointer((unsigned int)self->attr_uv, 2, GL_FLOAT, GL_FALSE, stride, (const void*)(2 * sizeof(float)));

    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    glDisableVertexAttribArray((unsigned int)self->attr_pos);
    glDisableVertexAttribArray((unsigned int)self->attr_uv);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void video_shader_draw(const video_shader *self, const video_shader_params *params, const unsigned int textures[FRAME_LAYOUT_MAX_PLANES]) {
    glUseProgram(self->program);
    set_uniforms(&self->uniforms, params);
    bind_textures(textures);
    draw_quad(self);
    glUseProgram(0);
}
