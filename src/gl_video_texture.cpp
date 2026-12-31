#include "gl_video_texture.hpp"
#ifdef __APPLE__
#include <OpenGL/gl.h>
#else
#include <GL/glew.h>
#endif

namespace {
// Rack draws in the same context. The upload takes a tightly packed CPU buffer.
class PixelUnpackGuard {
public:
	PixelUnpackGuard() {
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);

		glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
		glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rowLength);
		glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skipRows);
		glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skipPixels);

#ifdef __APPLE__
		// The native Syphon path uses PBOs on macOS. Keep the texture helper
		// linkable with the OpenGL 1.1 entry points on null-bridge builds.
		glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &buffer);
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
#endif
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
		glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
		glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
	}

	~PixelUnpackGuard() {
		glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
#ifdef __APPLE__
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(buffer));
#endif
		glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
		glPixelStorei(GL_UNPACK_ROW_LENGTH, rowLength);
		glPixelStorei(GL_UNPACK_SKIP_ROWS, skipRows);
		glPixelStorei(GL_UNPACK_SKIP_PIXELS, skipPixels);
	}

private:
	GLint texture = 0;
#ifdef __APPLE__
	GLint buffer = 0;
#endif
	GLint alignment = 4;
	GLint rowLength = 0;
	GLint skipRows = 0;
	GLint skipPixels = 0;
};
}

bool OpenGlVideoTexture::uploadRgba(const unsigned char* rgba, int width, int height, bool flipped) {
	if (!rgba || width <= 0 || height <= 0) {
		return false;
	}

	// Separate upload failures from errors left by a preceding widget.
	while (glGetError() != GL_NO_ERROR) {}
	PixelUnpackGuard unpack;
	if (!textureName) {
		glGenTextures(1, &textureName);
		if (!textureName) {
			return false;
		}
	}

	glBindTexture(GL_TEXTURE_2D, textureName);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	if (textureWidth != width || textureHeight != height) {
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	}
	else {
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	}

	if (glGetError() != GL_NO_ERROR) {
		textureWidth = 0;
		textureHeight = 0;
		return false;
	}
	textureWidth = width;
	textureHeight = height;
	textureFlipped = flipped;
	return true;
}

void OpenGlVideoTexture::destroy() {
	if (!textureName) {
		return;
	}

	GLuint doomedTexture = textureName;
	glDeleteTextures(1, &doomedTexture);
	textureName = 0;
	textureWidth = 0;
	textureHeight = 0;
}

bool OpenGlVideoTexture::isReady() const {
	return textureName != 0 && textureWidth > 0 && textureHeight > 0;
}

OpenGlTextureInfo OpenGlVideoTexture::info() const {
	OpenGlTextureInfo texture;
	texture.textureName = textureName;
	texture.textureTarget = GL_TEXTURE_2D;
	texture.width = textureWidth;
	texture.height = textureHeight;
	texture.flipped = textureFlipped;
	return texture;
}
