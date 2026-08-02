/*
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 *
 * (c)Copyright 2006 Hewlett-Packard Development Company, LP.
 *
 */

#include "C_Socket.hpp"
#include "Utils.hpp"

#include "iostream_t.hpp"

#include <cerrno>     // for errno
#include <cstring>    // for strerror
#include <unistd.h>   // for close()
#include <fcntl.h>

//#define BUFLEN       1024
//#define DECODEBUFLEN 2048
//#define DECODEBUFLEN 4096

#define SOCKET_ERROR(l,m) iostream_error << m << iostream_endl << iostream_flush
#ifdef DEBUG_MODE
#define SOCKET_DEBUG(l,m) iostream_error << m << iostream_endl << iostream_flush
#else
#define SOCKET_DEBUG(l,m)
#endif

static struct linger m_linger ;

void set_socket_linger(int P_onoff, int P_linger) {
  m_linger.l_onoff = P_onoff ;
  m_linger.l_linger = P_linger ;
}

// IPPROTO_SCTP (132) may be absent from very old headers; the kernel supports
// one-to-one SCTP sockets without needing libsctp at link time.
#ifndef IPPROTO_SCTP
#define IPPROTO_SCTP 132
#endif

// ---------------------------------------------------------------------------
// Minimal M3UA (RFC 4666) + SCCP (ITU UDT) encapsulation used to carry TCAP
// over SCTP as a simulated SIGTRAN stack between two Seagull instances.
//
//   M3UA common header (8) : ver=1, class=1 (Transfer), type=1 (DATA), length
//   Protocol Data param    : tag=0x0210, len, OPC, DPC, SI=3 (SCCP), NI,MP,SLS
//   SCCP UDT               : type=0x09, class=0, 3 pointers, called/calling
//                            party (route-on-SSN), data = TCAP
//
// The point codes / SSN are fixed constants: on a direct Seagull<->Seagull
// association nothing routes on them, they only make the framing well-formed.
// SCCP UDT carries the data length in one octet, so the TCAP payload must be
// <= 255 bytes (true for the tcap-ip example dialogues).
// ---------------------------------------------------------------------------
#define M3UA_OPC 1u
#define M3UA_DPC 2u
#define SCCP_SSN 0x08   /* MAP */

static void m3ua_put32(unsigned char *P_p, unsigned int P_v) {
  P_p[0] = (P_v >> 24) & 0xff ; P_p[1] = (P_v >> 16) & 0xff ;
  P_p[2] = (P_v >>  8) & 0xff ; P_p[3] =  P_v        & 0xff ;
}

// Wrap P_len TCAP bytes (<=255) into P_out (must hold P_len + 64). Returns the
// framed length, or 0 if the payload is too large to encapsulate.
static size_t m3ua_sccp_wrap(const unsigned char *P_tcap, size_t P_len,
                             unsigned char *P_out) {
  if (P_len > 255) return 0 ;

  size_t L_sccp_total = 11 + 1 + P_len ;   // UDT header(11) + data-len(1) + TCAP
  size_t L_pd_val     = 12 + L_sccp_total ; // OPC+DPC+SI+NI+MP+SLS(12) + SCCP
  size_t L_pd_param   = 4 + L_pd_val ;      // param tag+len(4) + value
  size_t L_total      = 8 + L_pd_param ;    // M3UA common header(8) + param
  size_t o = 0 ;

  // M3UA common header
  P_out[o++] = 0x01 ;                        // version
  P_out[o++] = 0x00 ;                        // reserved
  P_out[o++] = 0x01 ;                        // message class = Transfer
  P_out[o++] = 0x01 ;                        // message type  = DATA
  m3ua_put32(&P_out[o], (unsigned int)L_total) ; o += 4 ;
  // Protocol Data parameter (tag 0x0210)
  P_out[o++] = 0x02 ; P_out[o++] = 0x10 ;
  P_out[o++] = (unsigned char)((L_pd_param >> 8) & 0xff) ;
  P_out[o++] = (unsigned char)( L_pd_param       & 0xff) ;
  m3ua_put32(&P_out[o], M3UA_OPC) ; o += 4 ;
  m3ua_put32(&P_out[o], M3UA_DPC) ; o += 4 ;
  P_out[o++] = 0x03 ;                         // SI = SCCP
  P_out[o++] = 0x00 ;                         // NI
  P_out[o++] = 0x00 ;                         // MP
  P_out[o++] = 0x00 ;                         // SLS
  // SCCP UDT
  P_out[o++] = 0x09 ;                         // message type = UDT
  P_out[o++] = 0x00 ;                         // protocol class 0
  P_out[o++] = 0x03 ;                         // ptr to called  (octet 2 -> 5)
  P_out[o++] = 0x05 ;                         // ptr to calling (octet 3 -> 8)
  P_out[o++] = 0x07 ;                         // ptr to data    (octet 4 -> 11)
  P_out[o++] = 0x02 ; P_out[o++] = 0x42 ; P_out[o++] = SCCP_SSN ; // called
  P_out[o++] = 0x02 ; P_out[o++] = 0x42 ; P_out[o++] = SCCP_SSN ; // calling
  P_out[o++] = (unsigned char)P_len ;         // SCCP data length
  memcpy(&P_out[o], P_tcap, P_len) ; o += P_len ;
  return o ;
}

// Strip M3UA+SCCP from P_buf (P_len bytes). On success sets *P_tcap to the TCAP
// start inside P_buf and returns its length; returns 0 if malformed.
static size_t m3ua_sccp_unwrap(unsigned char *P_buf, size_t P_len,
                               unsigned char **P_tcap) {
  if (P_len < 12) return 0 ;
  if (P_buf[0] != 0x01 || P_buf[2] != 0x01 || P_buf[3] != 0x01) return 0 ; // M3UA DATA
  if (P_buf[8] != 0x02 || P_buf[9] != 0x10) return 0 ;                     // Protocol Data
  size_t L_sccp = 24 ;                        // OPC+DPC+SI+NI+MP+SLS after param hdr
  if (P_len < L_sccp + 5) return 0 ;
  if (P_buf[L_sccp] != 0x09) return 0 ;                                    // UDT
  size_t L_data_ptr_pos = L_sccp + 4 ;
  size_t L_data_len_pos = L_data_ptr_pos + P_buf[L_data_ptr_pos] ;
  if (L_data_len_pos >= P_len) return 0 ;
  size_t L_tcap_len = P_buf[L_data_len_pos] ;
  size_t L_tcap_pos = L_data_len_pos + 1 ;
  if (L_tcap_pos + L_tcap_len > P_len) return 0 ;
  *P_tcap = &P_buf[L_tcap_pos] ;
  return L_tcap_len ;
}

int C_Socket::get_prototype() {
  int L_ret ;

  switch (m_type) {
  case E_SOCKET_TCP_MODE:
  case E_SOCKET_SCTP_MODE:
    L_ret = SOCK_STREAM ;
    break ;
  case E_SOCKET_UDP_MODE:
    L_ret = SOCK_DGRAM ;
    break ;
  default:
    L_ret = -1 ;
    break ;
  }
  return L_ret ;
}

int C_SocketWithData::_call_write(unsigned char* P_data,
				  size_t P_size) {
  return (call_send(m_socket_id, P_data, P_size, 0));
}

int C_SocketWithData::_write(unsigned char* P_data,
			     size_t         P_size) {
  return (call_sendto(m_socket_id, P_data, P_size, 
		      0,
		      (struct sockaddr*)(void*)m_remote_sockaddr_ptr, 
		      (tool_socklen_t)*m_len_remote_sockaddr_ptr)) ;
}

size_t C_SocketListen::send_buffer(unsigned char     *P_data, 
                                   size_t             P_size) {
  return (0);
}

size_t C_SocketWithData::send_buffer(unsigned char     *P_data, 
                                     size_t             P_size){
  //                                     T_SockAddrStorage *P_remote_sockaddr,
  //                                     tool_socklen_t    *P_len_remote_sockaddr) {

  size_t L_size = 0 ;
  int    L_rc       ;

  // Encapsulate the outgoing payload in M3UA-DATA / SCCP-UDT when enabled.
  unsigned char L_m3ua_buf[8192] ;
  if (m_m3ua_framing && (P_size + 64) <= sizeof(L_m3ua_buf)) {
    size_t L_flen = m3ua_sccp_wrap(P_data, P_size, L_m3ua_buf) ;
    if (L_flen > 0) {
      P_data = L_m3ua_buf ;
      P_size = L_flen ;
    }
  }

  if (m_write_buf_size != 0) {

    // Try to send pending data 
    if (socket_is_stream(m_type)) {
      L_rc = _call_write(m_write_buf, m_write_buf_size) ;
    } else {
      L_rc = _write(m_write_buf, m_write_buf_size) ;
    }

    if (L_rc < 0) {
      SOCKET_ERROR(0,
                   "send failed [" << L_rc << "] [" << strerror(errno) << "]");
      switch (errno) {
      case EAGAIN:
        SOCKET_ERROR(0, "Flow control not implemented");
        break ;
      case ECONNRESET:
        break ;
      default:
        SOCKET_ERROR(0, "process error [" << errno << "] not implemented");
        break ;
      }
      return(0);
    } else {
      m_write_buf_size -= (size_t)L_rc;
      if ( m_write_buf_size == 0 )  {
        free(m_write_buf_start);
      } else {
        m_write_buf      += L_rc;
        return(0);
      }
    }

  }


  SOCKET_DEBUG(0, "C_Socket::send_buffer(" 
	    << m_socket_id << "," << P_data << "," << P_size << ")");
  
  SOCKET_DEBUG(0, "C_TransIP::send_buffer() id OK");
  
  L_size = 0 ;

  if (socket_is_stream(m_type)) {
    L_rc = _call_write(P_data, P_size) ;
  } else {
    L_rc = _write(P_data, P_size) ;
  }

  if (L_rc < 0) {
    SOCKET_ERROR(0, 
                 "send failed [" << L_rc << "] [" << strerror(errno) << "]");
    switch (errno) {
    case EAGAIN:
      SOCKET_ERROR(0, "Flow control not implemented");
      break ;
    case ECONNRESET:
      break ;
    default:
      SOCKET_ERROR(0, "process error [" << errno << "] not implemented");
      break ;
    }
  } else {
    L_size = P_size ;
    if(L_size != (size_t)L_rc){
       SOCKET_ERROR(0, "Sent message is incomplete");
       m_write_buf_size = P_size - L_rc;
       m_write_buf = (unsigned char *) malloc(m_write_buf_size);
       m_write_buf_start = m_write_buf; 
       memcpy(m_write_buf, P_data + L_rc, m_write_buf_size);
    }

  }
    
  SOCKET_DEBUG(0, "C_TransIP::send_buffer() return " << L_size);
  return (L_size);

}

C_Socket::C_Socket(C_Socket &P_Socket) {
  m_socket_id = P_Socket.m_socket_id   ; 
  m_channel_id = P_Socket.m_channel_id     ;
  m_type = P_Socket.m_type        ;
  m_src_port = P_Socket.m_src_port    ;
  m_state = P_Socket.m_state       ;
  m_buffer_size = P_Socket.m_buffer_size ;
  m_protocol = P_Socket.m_protocol ;
  m_closing = P_Socket.m_closing ;
  m_m3ua_framing = P_Socket.m_m3ua_framing ;
}

C_Socket::C_Socket(int P_channel_id) {
   SOCKET_DEBUG(1, "C_Socket::C_Socket (" 
		<< P_channel_id 
		<< ") id="
		<< m_socket_id);
   m_socket_id = -1 ;
   m_channel_id = P_channel_id ;
   m_state = E_SOCKET_STATE_NOT_READY ;
   m_closing = false ;
   m_m3ua_framing = false ;
}

C_Socket::C_Socket(T_SocketType P_type, 
		   int          P_port, 
		   int          P_channel_id) {
  
  SOCKET_DEBUG(1, "C_Socket::C_Socket (" 
	       << P_port << "," << P_channel_id << ") id=" << m_socket_id);

  m_socket_id = -1 ;
  m_type = P_type ;
  m_src_port = P_port ;

  m_channel_id = P_channel_id ;
  m_state = E_SOCKET_STATE_NOT_READY ;
  m_closing = false ;
   m_m3ua_framing = false ;
}

C_Socket::C_Socket(T_SocketType P_type, 
		   int          P_channel_id) {
  
  SOCKET_DEBUG(1, "C_Socket::C_Socket (" 
	       << P_channel_id << ") id=" << m_socket_id);
  m_socket_id = -1 ;
  m_type = P_type ;
  m_channel_id = P_channel_id ;
  m_state = E_SOCKET_STATE_NOT_READY ;
  m_closing = false ;
   m_m3ua_framing = false ;
}

bool C_Socket::closing() {
  return(m_closing);
}

void C_Socket::set_closing() {
  m_closing = true ;
}

C_pDataDecode C_Socket::get_decode() {
  return (NULL);
}
C_ProtocolBinaryFrame* C_Socket::get_protocol() {
  return (m_protocol);
}
T_pRcvMsgCtxtList C_Socket::get_list() {
  return (NULL);
}


void C_Socket::set_channel_id(int P_channel_id) {
  SOCKET_DEBUG(1, "C_Socket::set_channel_id(" << P_channel_id << ") id=" 
	       << m_socket_id);
  m_channel_id = P_channel_id ;
}

int C_Socket::_open(int                    P_socket_domain, 
		    size_t                 P_buffer_size,
		    C_ProtocolBinaryFrame *P_protocol) {
  
  int L_socket_domain ; /* socket domain */

  SOCKET_DEBUG(1, "C_Socket::_open ()");

  m_buffer_size = P_buffer_size ;
  L_socket_domain = P_socket_domain ; 

  /* allocate a free socket                 */
  /* Internet address family, Stream socket */
  m_socket_id = call_socket(L_socket_domain, get_prototype(),
                            (m_type == E_SOCKET_SCTP_MODE) ? IPPROTO_SCTP : 0);
  
  SOCKET_DEBUG(1, "m_socket_id [" << m_socket_id << "]");

  if (m_socket_id < 0) {
    perror("socket: allocation failed");
  }

  m_protocol = P_protocol ;

  set_properties();
  
  return (0) ;
}

C_Socket::~C_Socket() {
  SOCKET_DEBUG(1, "C_Socket::~C_Socket ()");
}

int C_Socket::get_id () {
  SOCKET_DEBUG(1, "C_Socket::get_id ()");
  return (m_socket_id);
}

int C_Socket::get_channel_id () {
  SOCKET_DEBUG(1, "C_Socket::get_id ()");
  return (m_channel_id);
}


void C_Socket::_close () {
  SOCKET_DEBUG(1, "C_Socket::_close ()");
  call_shutdown(m_socket_id, SHUT_RDWR);
  if (call_close(m_socket_id) != 0) {
    SOCKET_ERROR(0, 
		 "close socket ["
		 << m_socket_id
		 << "] failed ["
		 << errno
		 << "] ["
		 << strerror(errno)
		 << "]");
  }
}


void C_Socket::set_fd_set(fd_set *P_rSet, fd_set *P_wSet) {
  SOCKET_DEBUG(1, "C_Socket::set_fd_set () id=" << m_socket_id);
  switch (m_state) {
  case E_SOCKET_STATE_READY:
    FD_SET(m_socket_id, P_rSet);
    break ;
  case E_SOCKET_STATE_INPROGESS:
    FD_SET(m_socket_id, P_wSet);
    FD_SET(m_socket_id, P_rSet);
    break ;
  case E_SOCKET_STATE_NOT_READY:
    break ;
  }
}

void C_Socket::set_properties() {

  int           L_sock_opt ;
  unsigned int  L_max_buf_size ;
  //   struct linger L_linger ;
  int           L_flags ;

  if (socket_is_stream(m_type)) {
    L_sock_opt = 1 ;
    // fast reuse of the socket
    if (call_setsockopt(m_socket_id, 
		       SOL_SOCKET, SO_REUSEADDR, (void *)&L_sock_opt,
                   sizeof (L_sock_opt)) == -1) {
      SOCKET_ERROR(1, "setsockopt(SO_REUSEADDR) failed");
    }
    // no data grouped (TCP-only; SCTP one-to-one has no TCP_NODELAY option)
    if (m_type == E_SOCKET_TCP_MODE) {
      L_sock_opt = 1 ;
      if (call_setsockopt (m_socket_id,
			  IPPROTO_TCP, TCP_NODELAY, (void *)&L_sock_opt,
		      sizeof (L_sock_opt)) == -1) {
        SOCKET_ERROR(1, "setsockopt(TCP_NODELAY) failed");
      }
    }
    // max wait time after a close
    if (call_setsockopt (m_socket_id, SOL_SOCKET, SO_LINGER,
		    &m_linger, sizeof (m_linger)) < 0) {
      SOCKET_ERROR(1, "Unable to set SO_LINGER option");
    }



  }

  // size of recv buf
  L_max_buf_size = m_buffer_size ;
  if(call_setsockopt(m_socket_id, SOL_SOCKET, SO_SNDBUF,
		    &L_max_buf_size, sizeof(L_max_buf_size))) {
    SOCKET_ERROR(1,"Unable to set socket sndbuf");
  }

  // size of send buff
  L_max_buf_size = m_buffer_size ;
  if(call_setsockopt(m_socket_id, SOL_SOCKET, SO_RCVBUF,
		    &L_max_buf_size, sizeof(L_max_buf_size))) {
    SOCKET_ERROR(1, "Unable to set socket rcvbuf");
  }

  // non blocking mode
  L_flags = call_fcntl(m_socket_id, F_GETFL , NULL);
  L_flags |= O_NONBLOCK;
  call_fcntl(m_socket_id, F_SETFL , L_flags);

}

C_SocketListen::C_SocketListen(C_SocketListen &P_Socket)
  : C_Socket(P_Socket) {

  m_source_addr_info = P_Socket.m_source_addr_info ;
  m_read_buf_size = P_Socket.m_read_buf_size ;
  m_segm_buf_size = P_Socket.m_segm_buf_size ;

}

C_SocketListen::C_SocketListen(T_SocketType P_type, 
			       T_pIpAddr    P_addr, 
			       int          P_channel_id,
                               size_t       P_read_buf_size,
                               size_t       P_segm_buf_size)   
  : C_Socket(P_type, P_channel_id) {
  SOCKET_DEBUG(0, "C_SocketListen::C_SocketListen() id=" << m_socket_id);
  m_source_addr_info = P_addr ;
  m_read_buf_size = P_read_buf_size ;
  m_segm_buf_size = P_segm_buf_size ;
}


C_SocketListen::~C_SocketListen() {
  SOCKET_DEBUG(0, "C_SocketListen::~C_SocketListen() id=" << m_socket_id);
}

size_t C_SocketListen::received_buffer (unsigned char  *P_data, 
					size_t          P_size_buf,
					struct timeval *P_time) {
  SOCKET_DEBUG(0, "C_SocketListen::received_buffer() id=" << m_socket_id);
  return (0); 
}

int C_SocketListen::_call_listen (int P_max) {
  return (call_listen(m_socket_id, P_max));
}

int C_SocketListen::_open (size_t P_buffer_size, 
			   C_ProtocolBinaryFrame *P_protocol) {

   int		     L_rc          ; /* system calls return value storage */

   SOCKET_DEBUG(0, "C_SocketListen::_open()");

   L_rc = C_Socket::_open(get_domain(m_source_addr_info), 
			  P_buffer_size,
			  P_protocol) ;

   if (L_rc == 0) {

     /* bind the socket to the newly formed address */
     L_rc = call_bind(m_socket_id, 
		 (sockaddr *)(void *)&(m_source_addr_info->m_addr),
		 SOCKADDR_IN_SIZE(&(m_source_addr_info->m_addr)));
   /* check there was no error */
     if (L_rc) {
       SOCKET_ERROR(1, "bind [" << strerror(errno) << "]");
     } else {
       
       if (socket_is_stream(m_type)) {
	 /* ask the system to listen for incoming connections	*/
	 /* to the address we just bound. specify that up to		*/
	 /* 5 pending connection requests will be queued by the	*/
	 /* system, if we are not directly awaiting them using	*/
	 /* the accept() system call, when they arrive.		*/
	 L_rc = _call_listen(5);
	 	 
	 /* check there was no error */
	 if (L_rc) {
	   SOCKET_ERROR(1, "listen [" << strerror(errno) << "]");
	 }
       }

       m_state = E_SOCKET_STATE_READY ;
     }
   }

   return (L_rc);
  
}

C_Socket* C_SocketListen::create_socket_server(int *P_ret) {
  C_SocketServer* L_socket ;
  NEW_VAR(L_socket, C_SocketServer(this, m_channel_id, 
                                   m_read_buf_size, m_segm_buf_size));
  (*P_ret) = L_socket->_open(m_buffer_size, m_protocol) ;
  return (L_socket);
}

C_Socket* C_SocketListen::process_fd_set (fd_set           *P_rSet, 
					  fd_set           *P_wSet,
					  C_TransportEvent *P_event) {

  C_Socket        *L_socket = NULL ;
  int              L_ret ;
  
  SOCKET_DEBUG(0, "C_SocketListen::process_fd_set() id=" << m_socket_id);

  if (FD_ISSET(m_socket_id, P_rSet)) {
    L_socket = create_socket_server (&L_ret) ;
    if (L_ret == 0) {
      SOCKET_DEBUG(0, "C_SocketListen::process_fd_set() CNX");
      P_event->m_type = C_TransportEvent::E_TRANS_CONNECTION ;
      P_event->m_channel_id = m_channel_id ;
      P_event->m_id = L_socket->get_id() ;
    } else {
      SOCKET_DEBUG(0, "C_SocketListen::process_fd_set() NOEVENT open failed");
      DELETE_VAR(L_socket);
      P_event->m_type = C_TransportEvent::E_TRANS_NO_EVENT ;
    }
  } else {
    SOCKET_DEBUG(0, "C_SocketListen::process_fd_set() NOEVENT");
    P_event->m_type = C_TransportEvent::E_TRANS_NO_EVENT ;
  }

  return (L_socket);
}

T_SockAddrStorage* C_SocketListen::get_source_address() {
  return(&(m_source_addr_info->m_addr));
}

T_SocketType C_SocketListen::get_trans_type() {
  return(m_type);
}


C_SocketServer::C_SocketServer (C_SocketServer& P_Socket) 
  : C_SocketWithData (P_Socket) {
  m_listen_sock = P_Socket.m_listen_sock;
  m_source_udp_addr_info = P_Socket.m_source_udp_addr_info;
}

C_SocketServer::C_SocketServer(C_SocketListen *P_listen, 
			       int P_channel_id,
                               size_t P_read_buf_size,
                               size_t P_segm_buf_size)
  : C_SocketWithData(P_channel_id, P_read_buf_size, P_segm_buf_size) {
  SOCKET_DEBUG(0, "C_SocketServer::C_SocketServer() id=" << m_socket_id);
  m_listen_sock = P_listen ;
  m_source_udp_addr_info = NULL ;
  m_type = m_listen_sock->get_trans_type();
  m_m3ua_framing = m_listen_sock->get_m3ua_framing();
}

C_SocketServer::C_SocketServer(T_SocketType P_type, 
			       T_pIpAddr    P_addr, 
			       int          P_channel_id,
                               size_t       P_read_buf_size,
                               size_t       P_segm_buf_size)
  : C_SocketWithData(P_type,
                     P_addr,
                     P_channel_id, 
                     P_read_buf_size, 
                     P_segm_buf_size) {
  m_listen_sock = NULL ;
  m_source_udp_addr_info = P_addr ;     
  SOCKET_DEBUG(0, "C_SocketServer::C_SocketServer() id=" << m_socket_id);
}

int C_SocketServer::_open_udp (size_t P_buffer_size, 
			       C_ProtocolBinaryFrame *P_protocol) {

   int		     L_rc          ; /* system calls return value storage */

   SOCKET_DEBUG(0, "C_SocketServer::_open_udp()");

   L_rc = C_Socket::_open(get_domain(m_source_udp_addr_info), 
			  P_buffer_size,
			  P_protocol) ;

   if (L_rc == 0) {

     m_protocol = P_protocol ;
     
     m_buffer_size = P_buffer_size ;
     
     /* bind the socket to the newly formed address */
     L_rc = call_bind(m_socket_id, 
		 (sockaddr *)(void *)&(m_source_udp_addr_info->m_addr),
		 SOCKADDR_IN_SIZE(&(m_source_udp_addr_info->m_addr)));
   /* check there was no error */
     if (L_rc) {
       SOCKET_ERROR(1, "bind [" << strerror(errno) << "]");
     } else {
        m_remote_sockaddr         = m_source_udp_addr_info->m_addr;
        m_len_remote_sockaddr     = SOCKADDR_IN_SIZE(&(m_source_udp_addr_info->m_addr));
        m_remote_sockaddr_ptr     = &m_remote_sockaddr ;
        m_len_remote_sockaddr_ptr = &m_len_remote_sockaddr ;
        m_state = E_SOCKET_STATE_READY ;
     }
   }
   return (L_rc);
}

C_SocketServer::~C_SocketServer() {
  SOCKET_DEBUG(0, "C_SocketServer::~C_SocketServer() id=" << m_socket_id);
}

int C_SocketServer::_open(size_t P_buffer_size, 
			  C_ProtocolBinaryFrame *P_protocol) {

  tool_socklen_t L_size   ;
  int            L_rc = 0 ;

  SOCKET_DEBUG(0, "C_SocketServer::_open()");

  L_size = SOCKADDR_IN_SIZE(m_listen_sock->get_source_address());
  memset(&m_accepted_addr, 0, L_size);
  
  m_socket_id = call_accept (m_listen_sock->get_id(), 
                             (sockaddr *)(void *)&m_accepted_addr,
                             &L_size);
  

  m_protocol = P_protocol ;

  m_buffer_size = P_buffer_size ;

  set_properties () ;

  if (m_socket_id < 0) {
    SOCKET_ERROR(0, "accept failed for listen [" << m_listen_sock->get_id()
		 << "] [" << strerror(errno) << "]");
    L_rc = -1 ;
  } else {
    m_state = E_SOCKET_STATE_READY ;
  }

  return (L_rc);
}


C_SocketClient::C_SocketClient(C_SocketClient& P_Socket) 
  : C_SocketWithData (P_Socket) {
}

C_SocketClient::C_SocketClient(T_SocketType P_type, 
			       T_pIpAddr    P_addr, 
			       int          P_channel_id,
                               size_t       P_read_buf_size,
                               size_t       P_segm_buf_size)
  : C_SocketWithData(P_type, P_addr, P_channel_id, 
                     P_read_buf_size, P_segm_buf_size) {
  SOCKET_DEBUG(0, "C_SocketClient::C_SocketClient() id=" << m_socket_id);
}

C_SocketClient::~C_SocketClient() {
  SOCKET_DEBUG(0, "C_SocketClient::~C_SocketClient() id=" << m_socket_id);
}

int C_SocketClient::_open(T_pOpenStatus  P_status,
			  size_t         P_buffer_size,
			  C_ProtocolBinaryFrame *P_protocol) {

  int             L_rc = 0 ;
  
  SOCKET_DEBUG(0, "C_SocketClient::_open()");
  L_rc = C_Socket::_open(get_domain(m_remote_addr_info), 
			 P_buffer_size,
			 P_protocol) ;

  if (L_rc == 0) {
    
    if (socket_is_stream(m_type)) {
      
      if ((m_remote_addr_info->m_value_src != NULL) &&
          (m_remote_addr_info->m_port_src != -1)) {
        L_rc = call_bind(m_socket_id,
                         (sockaddr *)(void *)&(m_remote_addr_info->m_addr_src),
                         SOCKADDR_IN_SIZE(&(m_remote_addr_info->m_addr_src)));
        
        if (L_rc) {
          SOCKET_ERROR(1, "TCP Client bind [" << strerror(errno) << "]");
          *P_status = E_OPEN_FAILED ;
        }
      }
      
      L_rc = call_connect (m_socket_id, 
                           (struct sockaddr*)(void*)&(m_remote_addr_info->m_addr),
                           SOCKADDR_IN_SIZE(&(m_remote_addr_info->m_addr))) ;

      // Fix: check for FAILED status only, E_SOCKET_STATE_READY state will be set by the event mechanism
      // Vidhya 14/02/2008
      if ((L_rc) && (errno != EINPROGRESS) ) {
          SOCKET_ERROR(1, "connect failed [" 
                       << L_rc << "][" 
                       << strerror(errno) << "]");
          *P_status = E_OPEN_FAILED ;
      } else {
          m_state = E_SOCKET_STATE_INPROGESS ;
          *P_status = E_OPEN_DELAYED ;
          L_rc = 0 ;
      }
    } else {
      L_rc = call_bind(m_socket_id, 
                       (sockaddr *)(void *)&(m_remote_addr_info->m_addr_src),
                       SOCKADDR_IN_SIZE(&(m_remote_addr_info->m_addr_src)));
     
       if (L_rc) {
        SOCKET_ERROR(1, "bind [" << strerror(errno) << "]");
       } else {
        m_remote_sockaddr         = m_remote_addr_info->m_addr;
        m_len_remote_sockaddr     = SOCKADDR_IN_SIZE(&(m_remote_addr_info->m_addr));
        m_remote_sockaddr_ptr     = &m_remote_sockaddr ;
        m_len_remote_sockaddr_ptr = &m_len_remote_sockaddr ;
        
        m_state                   = E_SOCKET_STATE_READY ;
        *P_status                 = E_OPEN_OK ;
       }
    }
  }
  return (L_rc);
}

C_SocketWithData::C_SocketWithData(C_SocketWithData &P_Socket) 
  : C_Socket (P_Socket) {

  m_data_queue = P_Socket.m_data_queue ;
  m_remote_addr_info = P_Socket.m_remote_addr_info ;
  m_accepted_addr = P_Socket.m_accepted_addr ;

  m_read_buf_size = P_Socket.m_read_buf_size ;
  m_read_buf = P_Socket.m_read_buf      ;
  P_Socket.m_read_buf = NULL ;

  m_remote_sockaddr = P_Socket.m_remote_sockaddr     ; 
  m_len_remote_sockaddr = P_Socket.m_len_remote_sockaddr ;

  m_remote_sockaddr_ptr = P_Socket.m_remote_sockaddr_ptr     ; 
  m_len_remote_sockaddr_ptr = P_Socket.m_len_remote_sockaddr_ptr ;

  m_decode = P_Socket.m_decode   ;
  P_Socket.m_decode = NULL ;
  m_recv_msg_list = P_Socket.m_recv_msg_list ;
  P_Socket.m_recv_msg_list = NULL ;
  
}


C_SocketWithData::C_SocketWithData(int P_channel_id,
                                   size_t P_read_buf_size,
                                   size_t P_segm_buf_size) 
  : C_Socket (P_channel_id) {
  SOCKET_DEBUG(0, "C_SocketWithData::C_SocketWithData() id=" << m_socket_id);
  m_data_queue.clear();
  NEW_VAR(m_decode, C_DataDecode(P_segm_buf_size));
  NEW_VAR(m_recv_msg_list, T_RcvMsgCtxtList());
  m_recv_msg_list->clear();

  m_read_buf_size = P_read_buf_size ;
  ALLOC_TABLE(m_read_buf, char*, sizeof(char), m_read_buf_size);

  m_write_buf_size = 0;

}

C_SocketWithData::C_SocketWithData(T_SocketType P_type,
				   T_pIpAddr    P_addr,
				   int          P_channel_id,
                                   size_t       P_read_buf_size,
                                   size_t       P_segm_buf_size)
  : C_Socket (P_type, P_channel_id) {
  SOCKET_DEBUG(0, "C_SocketWithData::C_SocketWithData() id=" << m_socket_id);
  m_data_queue.clear();
  m_remote_addr_info = P_addr;

  NEW_VAR(m_decode, C_DataDecode(P_segm_buf_size));
  NEW_VAR(m_recv_msg_list, T_RcvMsgCtxtList());
  m_recv_msg_list->clear();

  m_read_buf_size = P_read_buf_size ;
  ALLOC_TABLE(m_read_buf, char*, sizeof(char), m_read_buf_size);

  m_write_buf_size = 0;

  m_remote_sockaddr_ptr     = NULL ;
  m_len_remote_sockaddr_ptr = NULL ;

  m_len_remote_sockaddr = SOCKADDR_IN_SIZE(&m_remote_sockaddr);
  memset(&m_remote_sockaddr, 0, m_len_remote_sockaddr);
}

C_pDataDecode C_SocketWithData::get_decode() {
  return (m_decode);
}

T_pRcvMsgCtxtList C_SocketWithData::get_list() {
  return (m_recv_msg_list);
}

C_SocketWithData::~C_SocketWithData() {
  SOCKET_DEBUG(0, "C_SocketWithData::~C_SocketWithData()");
  if (!m_data_queue.empty()) {
    m_data_queue.erase(m_data_queue.begin(), m_data_queue.end());
  }
  DELETE_VAR(m_decode);
  if (!m_recv_msg_list->empty()) {
    // to do delete message
    m_recv_msg_list->erase(m_recv_msg_list->begin(),
			   m_recv_msg_list->end());
  }
  DELETE_VAR(m_recv_msg_list);

  m_read_buf_size = 0 ;
  FREE_TABLE(m_read_buf);
  m_write_buf_size = 0 ;
}

int C_SocketWithData::_call_read() { 
  return (call_read(m_socket_id, m_read_buf, m_read_buf_size)) ;
}


C_Socket* C_SocketWithData::process_fd_ready(fd_set *P_rSet, 
                                             fd_set *P_wSet, 
                                             C_TransportEvent *P_event) {
  
  int             L_rc ;
  T_pDataRcv      L_data ;
  struct timezone L_timeZone ;             

  if (FD_ISSET(m_socket_id, P_rSet)) {
    if (socket_is_stream(m_type)) {
      L_rc = _call_read();
    } else {
      L_rc = _read();
    }

    // Strip the M3UA/SCCP encapsulation before the payload reaches the decoder.
    // (SCTP preserves message boundaries, so one read == one M3UA DATA message.)
    if (m_m3ua_framing && L_rc > 0) {
      unsigned char *L_tcap = NULL ;
      size_t L_tlen = m3ua_sccp_unwrap((unsigned char*)m_read_buf,
                                       (size_t)L_rc, &L_tcap) ;
      if ((L_tlen > 0) && (L_tcap != NULL)) {
        memmove(m_read_buf, L_tcap, L_tlen) ;
        L_rc = (int)L_tlen ;
      }
    }

    if (L_rc <= 0) {
      SOCKET_DEBUG(0, "C_SocketWithData::process_fd_set() CLOSED");
      P_event->m_type = C_TransportEvent::E_TRANS_CLOSED ;
      P_event->m_channel_id = m_channel_id ;
      P_event->m_id = m_socket_id ;
    } else {
      SOCKET_DEBUG(0, "C_SocketWithData::process_fd_set() RCV " << L_rc);
      
      ALLOC_VAR(L_data, T_pDataRcv, sizeof(T_DataRcv));
      gettimeofday(&(L_data->m_time), &L_timeZone);
      
      P_event->m_type = C_TransportEvent::E_TRANS_RECEIVED ;
      P_event->m_channel_id = m_channel_id ;
      P_event->m_id = m_socket_id ;
      L_data->m_size = L_rc ;
      ALLOC_TABLE(L_data->m_data, 
                  unsigned char*, 
                  sizeof(unsigned char*), 
                  L_rc);
      memcpy(L_data->m_data, m_read_buf, L_rc);
      m_data_queue.push_back(L_data);
    }
  } else {
    SOCKET_DEBUG(0, "C_SocketWithData::process_fd_set() NOEVENT");
    P_event->m_type = C_TransportEvent::E_TRANS_NO_EVENT ;
  }
  return (NULL);
}

C_Socket* C_SocketWithData::process_fd_in_progess(fd_set *P_rSet, 
                                                  fd_set *P_wSet, 
                                                  C_TransportEvent *P_event) {
  int             L_sock_opt ;
  socklen_t       L_opt_len ;

  L_opt_len = sizeof (L_sock_opt);
  
  if (FD_ISSET(m_socket_id, P_wSet)) {
    if (getsockopt(m_socket_id, SOL_SOCKET, SO_ERROR, (void *)&L_sock_opt,
                   &L_opt_len) == -1) {
      SOCKET_ERROR(1, "getsockopt(SO_ERROR) failed");
    }
    if (L_sock_opt == 0) {
      m_state = E_SOCKET_STATE_READY ;
      P_event->m_type = C_TransportEvent::E_TRANS_OPEN ;
      P_event->m_channel_id = m_channel_id ;
      P_event->m_id = m_socket_id ;
    } else {
      P_event->m_type = C_TransportEvent::E_TRANS_OPEN_FAILED ;
      P_event->m_channel_id = m_channel_id ;
      P_event->m_id = m_socket_id ;
      SOCKET_ERROR(1, "delayed operation error for ["
                   << m_socket_id << "]");
    }
  }


  return (NULL);
}


C_Socket* C_SocketWithData::process_fd_set (fd_set* P_rSet,
					    fd_set* P_wSet,
					    C_TransportEvent *P_event) {

  C_Socket* L_socket = NULL ;

  SOCKET_DEBUG(0, "C_SocketWithData::process_fd_set() id=" << m_socket_id);

  switch (m_state) {

  case E_SOCKET_STATE_READY:

    L_socket = process_fd_ready(P_rSet, P_wSet, P_event);
    break ;

  case E_SOCKET_STATE_INPROGESS:
    L_socket = process_fd_in_progess(P_rSet, P_wSet, P_event);
    break ;

  case E_SOCKET_STATE_NOT_READY:
    break ;

  }

  return (L_socket);
}

size_t C_SocketWithData::received_buffer(unsigned char *P_data, 
					 size_t          P_size_buf,
					 struct timeval *P_time) {

  size_t                  L_size = 0 ;
  T_DataRcvList::iterator L_it ;
  T_pDataRcv              L_data ;
  
  SOCKET_DEBUG(0, "C_SocketWithData::received_buffer() id=" << m_socket_id);

  if (!m_data_queue.empty()) {
    L_it = m_data_queue.begin();
    L_data = *L_it ;
    m_data_queue.erase(L_it);
    L_size = L_data->m_size ;
    SOCKET_DEBUG(0, "C_SocketWithData::received_buffer() size=" << L_size);
    memcpy(P_data, L_data->m_data, L_size);
    //    memmove(P_data, L_data->m_data, L_size);
    //    SOCKET_DEBUG(0, "C_SocketWithData::received_buffer() L_buf=" 
    //		 << L_data->m_data);
    *P_time = L_data->m_time ;
    FREE_TABLE(L_data->m_data);
    FREE_VAR(L_data) ;
  }

  SOCKET_DEBUG(0, "C_SocketWithData::received_buffer() return=" 
	       << L_size);
  return (L_size);
}

int C_SocketServer::_read () {
  return (call_recvfrom(m_socket_id, 
                        m_read_buf, 
                        m_read_buf_size,
                        0,
                        (sockaddr *)(void *)m_remote_sockaddr_ptr, 
                        m_len_remote_sockaddr_ptr));
}

int C_SocketClient::_read () {
  return (call_recvfrom(m_socket_id, 
                        m_read_buf, 
                        m_read_buf_size,
                        0,
                        NULL,
                        NULL));
}


// End of file
