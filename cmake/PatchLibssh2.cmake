function(replace_once path old new)
    file(READ "${path}" content)
    string(FIND "${content}" "${old}" position)
    if(position EQUAL -1)
        string(FIND "${content}" "${new}" patched)
        if(NOT patched EQUAL -1)
            return()
        endif()
        message(FATAL_ERROR "Cannot apply the WinSSH SFTP channel extension to ${path}")
    endif()
    string(REPLACE "${old}" "${new}" content "${content}")
    file(WRITE "${path}" "${content}")
endfunction()

set(header "${LIBSSH2_SOURCE_DIR}/include/libssh2_sftp.h")
set(source "${LIBSSH2_SOURCE_DIR}/src/sftp.c")

replace_once("${header}"
[=[LIBSSH2_API LIBSSH2_SFTP *libssh2_sftp_init(LIBSSH2_SESSION *session);
LIBSSH2_API int libssh2_sftp_shutdown]=]
[=[LIBSSH2_API LIBSSH2_SFTP *libssh2_sftp_init(LIBSSH2_SESSION *session);
/* Starts SFTP over an existing exec channel. Takes ownership of the channel. */
LIBSSH2_API LIBSSH2_SFTP *
libssh2_sftp_init_channel(LIBSSH2_SESSION *session,
                          LIBSSH2_CHANNEL *channel);
LIBSSH2_API int libssh2_sftp_shutdown]=]
)

replace_once("${source}"
[=[static LIBSSH2_SFTP *sftp_init(LIBSSH2_SESSION *session)]=]
[=[static LIBSSH2_SFTP *sftp_init(LIBSSH2_SESSION *session, LIBSSH2_CHANNEL *channel)]=]
)

replace_once("${source}"
[=[        session->sftpInit_channel =
            _libssh2_channel_open(session, "session", sizeof("session") - 1,
                                  LIBSSH2_CHANNEL_WINDOW_DEFAULT,
                                  LIBSSH2_CHANNEL_PACKET_DEFAULT, NULL, 0);
        if(!session->sftpInit_channel) {
            if(libssh2_session_last_errno(session) == LIBSSH2_ERROR_EAGAIN) {
                _libssh2_error(session, LIBSSH2_ERROR_EAGAIN,
                               "Would block starting up channel");
            }
            else {
                _libssh2_error(session, LIBSSH2_ERROR_CHANNEL_FAILURE,
                               "Unable to startup channel");
                session->sftpInit_state = libssh2_NB_state_idle;
            }
            return NULL;
        }]=]
[=[        if(channel)
            session->sftpInit_channel = channel;
        else {
            session->sftpInit_channel =
                _libssh2_channel_open(session, "session", sizeof("session") - 1,
                                      LIBSSH2_CHANNEL_WINDOW_DEFAULT,
                                      LIBSSH2_CHANNEL_PACKET_DEFAULT, NULL, 0);
            if(!session->sftpInit_channel) {
                if(libssh2_session_last_errno(session) == LIBSSH2_ERROR_EAGAIN) {
                    _libssh2_error(session, LIBSSH2_ERROR_EAGAIN,
                                   "Would block starting up channel");
                }
                else {
                    _libssh2_error(session, LIBSSH2_ERROR_CHANNEL_FAILURE,
                                   "Unable to startup channel");
                    session->sftpInit_state = libssh2_NB_state_idle;
                }
                return NULL;
            }
        }]=]
)

replace_once("${source}"
[=[        int ret = _libssh2_channel_process_startup(session->sftpInit_channel,
                                                   "subsystem",
                                                   sizeof("subsystem") - 1,
                                                   "sftp",
                                                   strlen("sftp"));
        if(ret == LIBSSH2_ERROR_EAGAIN) {
            _libssh2_error(session, LIBSSH2_ERROR_EAGAIN,
                           "Would block to request SFTP subsystem");
            return NULL;
        }
        else if(ret) {
            _libssh2_error(session, LIBSSH2_ERROR_CHANNEL_FAILURE,
                           "Unable to request SFTP subsystem");
            goto sftp_init_error;
        }]=]
[=[        if(!channel) {
            int ret = _libssh2_channel_process_startup(session->sftpInit_channel,
                                                       "subsystem",
                                                       sizeof("subsystem") - 1,
                                                       "sftp",
                                                       strlen("sftp"));
            if(ret == LIBSSH2_ERROR_EAGAIN) {
                _libssh2_error(session, LIBSSH2_ERROR_EAGAIN,
                               "Would block to request SFTP subsystem");
                return NULL;
            }
            else if(ret) {
                _libssh2_error(session, LIBSSH2_ERROR_CHANNEL_FAILURE,
                               "Unable to request SFTP subsystem");
                goto sftp_init_error;
            }
        }]=]
)

replace_once("${source}"
[=[    BLOCK_ADJUST_ERRNO(ptr, session, sftp_init(session));
    return ptr;
}

/* sftp_shutdown]=]
[=[    BLOCK_ADJUST_ERRNO(ptr, session, sftp_init(session, NULL));
    return ptr;
}

LIBSSH2_API LIBSSH2_SFTP *libssh2_sftp_init_channel(LIBSSH2_SESSION *session,
                                                    LIBSSH2_CHANNEL *channel)
{
    LIBSSH2_SFTP *ptr;

    if(!session || !channel)
        return NULL;

    if(!(session->state & LIBSSH2_STATE_AUTHENTICATED)) {
        _libssh2_error(session, LIBSSH2_ERROR_INVAL,
                       "session not authenticated yet");
        return NULL;
    }

    BLOCK_ADJUST_ERRNO(ptr, session, sftp_init(session, channel));
    return ptr;
}

/* sftp_shutdown]=]
)
