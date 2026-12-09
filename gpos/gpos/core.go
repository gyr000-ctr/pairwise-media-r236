package gpos

import "errors"

// MaxCount 是单条记录允许的最大元素数。
const MaxCount = 256

// ErrCode 是错误编号。
type ErrCode int

// 错误编号表。
const (
	ErrTooLong  ErrCode = 1
	ErrChecksum ErrCode = 2
	ErrVersion  ErrCode = 3
	ErrTrunc    ErrCode = 4
)

// ErrTruncated 是 Close 时存在不完整记录返回的错误。
var ErrTruncated = errors.New("gpos: truncated record")

// Parser 逐字节增量解析记录流。
//
// 记录格式：版本字节(1/2/3) + 计数字段(大端，宽度 1/2/4 字节) +
// cnt 个 4 字节小端 uint32；版本 3 在尾部追加 1 字节校验和
// （数据字节和对 256 取模）。每条完整记录产出一个 float64，
// 即记录内非零值的个数。
type Parser struct {
	buf  []byte // 不完整记录的字节，长度始终小于一条完整记录
	errs []ErrCode
}

func width(ver byte) (int, bool) {
	switch ver {
	case 1:
		return 1, true
	case 2:
		return 2, true
	case 3:
		return 4, true
	}
	return 0, false
}

// New 构造解析器。
func New() *Parser {
	return &Parser{}
}

// recordLen 根据 b 中已有的字节计算完整记录的总长度。
// ok 为 false 表示头部尚不完整，无法确定长度。
func recordLen(b []byte) (total int, ok bool) {
	if len(b) == 0 {
		return 0, false
	}
	w, valid := width(b[0])
	if !valid {
		return 1, true // 非法版本：单字节即构成一条坏记录
	}
	if len(b) < 1+w {
		return 0, false
	}
	cnt := 0
	for i := 0; i < w; i++ {
		cnt = cnt<<8 | int(b[1+i])
	}
	if cnt > MaxCount {
		return 1 + w, true // 超长：仅头部构成一条坏记录
	}
	total = 1 + w + cnt*4
	if b[0] == 3 {
		total++
	}
	return total, true
}

// parseOne 从 b 的开头解析一条记录。b 必须包含完整记录。
// 坏记录返回错误编号，好记录返回非零值个数。
func parseOne(b []byte) (count float64, ec ErrCode, bad bool) {
	ver := b[0]
	w, valid := width(ver)
	if !valid {
		return 0, ErrVersion, true
	}
	cnt := 0
	for i := 0; i < w; i++ {
		cnt = cnt<<8 | int(b[1+i])
	}
	if cnt > MaxCount {
		return 0, ErrTooLong, true
	}
	body := b[1+w : 1+w+cnt*4]
	n := 1 + w + cnt*4
	if ver == 3 {
		sum := byte(0)
		for _, c := range body {
			sum += c
		}
		if sum != b[n] {
			return 0, ErrChecksum, true
		}
	}
	for i := 0; i < len(body); i += 4 {
		v := uint32(body[i]) | uint32(body[i+1])<<8 |
			uint32(body[i+2])<<16 | uint32(body[i+3])<<24
		if v != 0 { // 零值不是正数
			count++
		}
	}
	return count, 0, false
}

// Feed 喂入一段字节，返回本次解出的结果。
// 畸形记录被跳过并记入 Errors，解析在后续记录上继续。
func (p *Parser) Feed(chunk []byte) ([]float64, error) {
	var out []float64
	for len(chunk) > 0 {
		if len(p.buf) > 0 {
			// 只补齐当前这条不完整记录所需的字节，
			// 避免把整段 chunk 拷进内部缓冲。
			total, ok := recordLen(p.buf)
			if !ok {
				// 头部未齐：先补版本字节，再补计数字段。
				need := 1
				if len(p.buf) >= 1 {
					if w, valid := width(p.buf[0]); valid {
						need = 1 + w
					}
				}
				take := need - len(p.buf)
				if take > len(chunk) {
					take = len(chunk)
				}
				p.buf = append(p.buf, chunk[:take]...)
				chunk = chunk[take:]
				if len(p.buf) < need {
					break
				}
				total, ok = recordLen(p.buf)
				if !ok {
					continue // 版本非法时 recordLen 必然 ok
				}
			}
			if len(p.buf) < total {
				take := total - len(p.buf)
				if take > len(chunk) {
					take = len(chunk)
				}
				p.buf = append(p.buf, chunk[:take]...)
				chunk = chunk[take:]
				if len(p.buf) < total {
					break
				}
			}
			count, ec, bad := parseOne(p.buf)
			if bad {
				p.errs = append(p.errs, ec)
			} else {
				out = append(out, count)
			}
			p.buf = p.buf[:0]
		} else {
			total, ok := recordLen(chunk)
			if !ok || len(chunk) < total {
				// 记录不完整：留存尾部，等待下次喂入。
				p.buf = append(p.buf, chunk...)
				break
			}
			count, ec, bad := parseOne(chunk)
			if bad {
				p.errs = append(p.errs, ec)
			} else {
				out = append(out, count)
			}
			chunk = chunk[total:]
		}
	}
	return out, nil
}

// Close 结束解析；若仍有不完整的记录则记录截断错误。
func (p *Parser) Close() error {
	if len(p.buf) > 0 {
		p.errs = append(p.errs, ErrTrunc)
		p.buf = p.buf[:0]
		return ErrTruncated
	}
	return nil
}

// Errors 返回错误编号序列。
func (p *Parser) Errors() []ErrCode {
	return p.errs
}
