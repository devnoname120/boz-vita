package main

import (
	"log"
	"os"
)

type serverLogger struct {
	debug bool
	base  *log.Logger
}

func newServerLogger(debug bool) *serverLogger {
	return &serverLogger{debug: debug, base: log.New(os.Stderr, "", log.Ldate|log.Ltime|log.Lmicroseconds)}
}

func (l *serverLogger) info(format string, args ...interface{}) {
	l.base.Printf("INFO "+format, args...)
}

func (l *serverLogger) warning(format string, args ...interface{}) {
	l.base.Printf("WARNING "+format, args...)
}

func (l *serverLogger) debugf(format string, args ...interface{}) {
	if l.debug {
		l.base.Printf("DEBUG "+format, args...)
	}
}

var serverLog = newServerLogger(false)
