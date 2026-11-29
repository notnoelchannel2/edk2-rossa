/*
 * Shared firmware log in RAM (PcdFwLogBase/PcdFwLogSize). Every module's
 * SerialPortWrite (FrameBufferSerialPortLib) appends to it, PrePi resets it
 * once per boot, and the diagnostics app shows it. When full, the beginning
 * is kept and further output only counted in Lost.
 */

#ifndef _FW_LOG_H_
#define _FW_LOG_H_

#define FW_LOG_MAGIC  SIGNATURE_32 ('F', 'W', 'L', 'G')

typedef struct {
  UINT32  Magic;
  UINT32  Size;     /* bytes of text space after the header */
  UINT32  Used;     /* bytes of text stored */
  UINT32  Lost;     /* bytes dropped because the log was full */
} FW_LOG_HEADER;

/* Start an empty log (PrePi, once per boot). No-op if PcdFwLogBase is 0. */
VOID
EFIAPI
FwLogReset (
  VOID
  );

#endif
