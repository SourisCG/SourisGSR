#ifndef MGLWIN_WIN32_INTERNAL_HPP
#define MGLWIN_WIN32_INTERNAL_HPP

namespace mglwin {

/* Releases still-alive WGL contexts/windows and global text engine resources. */
void win32_shutdown();

/* Called by the text engine when the process-wide DirectWrite objects are no
   longer needed. Safe to call multiple times. */
void text_engine_shutdown();

} // namespace mglwin

#endif // MGLWIN_WIN32_INTERNAL_HPP
