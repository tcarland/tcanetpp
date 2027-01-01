/**
  * @file CmdBuffer.cpp
  *
  * @section LICENSE
  *
  * Copyright (c) 2001-2027 Timothy Charlton Arland <tcarland@gmail.com>
  *
  * This file is part of tcanetpp.
  *
  * tcanetpp is free software: you can redistribute it and/or modify
  * it under the terms of the GNU Lesser General Public License as
  * published by the Free Software Foundation, either version 3 of
  * the License, or (at your option) any later version.
  *
  * tcanetpp is distributed in the hope that it will be useful,
  * but WITHOUT ANY WARRANTY; without even the implied warranty of
  * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  * GNU Lesser General Public License for more details.
  *
  * You should have received a copy of the GNU Lesser General Public
  * License along with tcanetpp.
  * If not, see <http://www.gnu.org/licenses/>.
 **/
#define _TCANETPP_CMDBUFFER_CPP_

#include "util/CmdBuffer.h"
#include "Exception.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>


namespace tcanetpp {


const char*  CmdBuffer::EOL = "\n";


CmdBuffer::CmdBuffer ( size_t bufsize )
    : _cmdbuf(nullptr),
      _file(nullptr),
      _pid(-1),
      _bufsize(bufsize),
      _eol(*CmdBuffer::EOL),
      _init(false)
{}


CmdBuffer::CmdBuffer ( const std::string & cmd, size_t bufsize, bool allowShell )
    : _cmdbuf(nullptr),
      _file(nullptr),
      _pid(-1),
      _bufsize(bufsize),
      _cmd(cmd),
      _eol(*CmdBuffer::EOL),
      _init(false)
{
    if ( ! this->open(cmd, allowShell) )
        throw ( Exception(this->_errstr) );
}


CmdBuffer::CmdBuffer ( const std::vector<std::string> & args, size_t bufsize )
    : _cmdbuf(nullptr),
      _file(nullptr),
      _pid(-1),
      _bufsize(bufsize),
      _eol(*CmdBuffer::EOL),
      _init(false)
{
    if ( ! this->open(args) )
        throw ( Exception(this->_errstr) );
}


CmdBuffer::~CmdBuffer()
{
    if ( _init )
        this->close();
    if ( _cmdbuf )
        delete _cmdbuf;
}


/** Opens a command via popen(). By default (allowShell = false), rejects
  * shell expansion and chaining metacharacters as a guardrail. Prefer the
  * argv overload when passing dynamic or untrusted arguments.
 **/
bool
CmdBuffer::open ( const std::string & cmd, bool allowShell )
{
    FILE * f = nullptr;

    if ( _init )
        this->close();

    if ( _bufsize < MINIMUM_CMDBUFFER_SIZE || _bufsize > MAXIMUM_CMDBUFFER_SIZE ) {
        _errstr = "CmdBuffer error, buffersize out of bounds";
        return false;
    }

    if ( cmd.empty() ) {
        _errstr = "CmdBuffer::open() error, empty command string";
        return false;
    }

    if ( ! allowShell && CmdBuffer::hasShellMetachars(cmd) ) {
        _errstr = "CmdBuffer::open() error, command contains disallowed shell metacharacters";
        return false;
    }

    _cmd = cmd;

    if ( (f = ::popen(cmd.c_str(), "r")) == nullptr ) {
        _errstr = "CmdBuffer::open() error in popen, failed to open pipe stream";
        return false;
    }

    _cmdbuf = new StreamBuffer(f, std::ios_base::in, _bufsize);

    if ( ! _cmdbuf->is_open() ) {
        _errstr = "CmdBuffer::open() failed.";
        delete _cmdbuf;
        _cmdbuf = nullptr;
        ::pclose(f);
    } else {
        _init = true;
        _file = f;
        _pid  = -1;
    }

    return _init;
}


/** Opens a command directly via fork()/execvp() without invoking a shell. **/
bool
CmdBuffer::open ( const std::vector<std::string> & args )
{
    if ( _init )
        this->close();

    if ( _bufsize < MINIMUM_CMDBUFFER_SIZE || _bufsize > MAXIMUM_CMDBUFFER_SIZE ) {
        _errstr = "CmdBuffer error, buffersize out of bounds";
        return false;
    }

    if ( args.empty() || args[0].empty() ) {
        _errstr = "CmdBuffer::open() error, empty command argument list";
        return false;
    }

    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    _cmd.clear();

    for ( size_t i = 0; i < args.size(); ++i ) {
        argv.push_back(const_cast<char*>(args[i].c_str()));
        if ( i > 0 )
            _cmd += ' ';
        _cmd += args[i];
    }
    argv.push_back(nullptr);

    int pipefd[2];
    if ( ::pipe(pipefd) == -1 ) {
        _errstr = "CmdBuffer::open() error in pipe: " + std::string(::strerror(errno));
        return false;
    }
    ::fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(pipefd[1], F_SETFD, FD_CLOEXEC);

    pid_t pid = ::fork();
    if ( pid < 0 ) {
        _errstr = "CmdBuffer::open() error in fork: " + std::string(::strerror(errno));
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        return false;
    }

    if ( pid == 0 ) {
        ::close(pipefd[0]);
        if ( pipefd[1] != STDOUT_FILENO ) {
            while ( ::dup2(pipefd[1], STDOUT_FILENO) == -1 && errno == EINTR ) {}
            ::close(pipefd[1]);
        } else {
            ::fcntl(STDOUT_FILENO, F_SETFD, 0);
        }
        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }

    ::close(pipefd[1]);

    FILE * f = ::fdopen(pipefd[0], "r");
    if ( f == nullptr ) {
        _errstr = "CmdBuffer::open() error in fdopen: " + std::string(::strerror(errno));
        ::close(pipefd[0]);
        int status = 0;
        while ( ::waitpid(pid, &status, 0) == -1 && errno == EINTR ) {}
        return false;
    }

    _cmdbuf = new StreamBuffer(f, std::ios_base::in, _bufsize);

    if ( ! _cmdbuf->is_open() ) {
        _errstr = "CmdBuffer::open() failed.";
        delete _cmdbuf;
        _cmdbuf = nullptr;
        ::fclose(f);
        int status = 0;
        while ( ::waitpid(pid, &status, 0) == -1 && errno == EINTR ) {}
    } else {
        _init = true;
        _file = f;
        _pid  = pid;
    }

    return _init;
}


int
CmdBuffer::close()
{
    int rt = -1;

    if ( _init && _cmdbuf ) {
        _cmdbuf->close();

        if ( _pid > 0 ) {
            ::fclose(_file);
            _file = nullptr;

            int status = 0;
            while ( ::waitpid(_pid, &status, 0) == -1 ) {
                if ( errno != EINTR ) {
                    status = -1;
                    break;
                }
            }
            if ( status != -1 && WIFEXITED(status) )
                rt = WEXITSTATUS(status);
            _pid = -1;
        } else if ( _file ) {
            int status = ::pclose(_file);
            _file = nullptr;
            if ( status != -1 && WIFEXITED(status) )
                rt = WEXITSTATUS(status);
        }

        delete _cmdbuf;
        _cmdbuf = nullptr;
    }
    _init = false;

    return rt;
}


bool
CmdBuffer::isOpen() const
{
    if ( _init )
        return _cmdbuf->is_open();

    return false;
}


bool
CmdBuffer::haveData() const
{
    if ( ! _init )
        return false;

    if ( _cmdbuf->sgetc() == EOF )
        return false;

    return true;
}


strmsz_t
CmdBuffer::inAvail()
{
    if ( ! _init )
    	return 0;

    return _cmdbuf->in_avail();
}


std::string
CmdBuffer::getLine()
{
    char        ch;
    std::string line = "";

    while ( _cmdbuf->sgetc() != EOF && (ch = _cmdbuf->sbumpc()) != _eol )
        line += ch;

    return line;
}


void
CmdBuffer::getAllLines ( StringBuffer & lines )
{
    std::string line = "";

    lines.clear();

    if ( ! _init )
        return;

    while ( this->haveData() )
    {
        line = this->getLine();
        lines.push_back(line);
    }

    return;
}


bool
CmdBuffer::putLine ( const std::string & line )
{
    std::streamsize  n;

    n  = _cmdbuf->sputn(line.c_str(), line.length());

    if ( n != (std::streamsize) line.length() )
        return true;

    return true;
}


std::string
CmdBuffer::getCommand() const
{
    return _cmd;
}


std::string
CmdBuffer::getErrorStr() const
{
    return _errstr;
}


char
CmdBuffer::getEOL() const
{
    return _eol;
}


void
CmdBuffer::setEOL ( char eol )
{
    _eol = eol;
}


bool
CmdBuffer::hasShellMetachars ( const std::string & cmd )
{
    static const char * kShellMeta = "$`;|&<>\n\r";

    if ( cmd.find('\0') != std::string::npos )
        return true;

    return cmd.find_first_of(kShellMeta) != std::string::npos;
}

} // namespace

//  _TCANETPP_CMDBUFFER_CPP_
