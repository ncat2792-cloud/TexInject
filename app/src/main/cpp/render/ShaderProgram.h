#pragma once

#include "core/Json.h"
#include <GLES3/gl3.h>
#include <string>

namespace infinite::render {

inline void attachShader(GLuint program, GLenum kind, const char* text) {
    const GLuint shader = glCreateShader(kind);
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    glAttachShader(program, shader);
    glDeleteShader(shader);
}

inline GLuint linkProgram(const char* vertex, const char* fragment) {
    const GLuint program = glCreateProgram();
    attachShader(program, GL_VERTEX_SHADER, vertex);
    attachShader(program, GL_FRAGMENT_SHADER, fragment);
    glLinkProgram(program);
    GLint linked;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        GLint length;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
        std::string log(length, '\0');
        glGetProgramInfoLog(program, length, nullptr, log.data());
        glDeleteProgram(program);
        throw Error("render_program", "世界绘制着色器链接失败 " + log);
    }
    return program;
}

}
