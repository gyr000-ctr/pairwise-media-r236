package gparity

import "errors"

// MaxCount 是单条记录允许的最大元素数。
const MaxCount = 256

// ErrCode 是错误编号。
type ErrCode int

// 错误编号表。
const (
	ErrTooLong  ErrCode = 1 // 记录长度超过上限
	ErrChecksum ErrCode = 2 // 校验不符
	ErrVersion  ErrCode = 3 // 版本号不支持
	ErrTrunc    ErrCode = 4 // 记录截断
)

// 解析状态。Parser 按字节逐位推进，任何时刻只保存当前记录的少量标量状态，
// 不缓存输入流；因此无论 Feed 如何切分，结果与错误序列都与整条重算一致。
const (
	stVersion  byte = iota // 等待版本字节
	stCount                // 读取大端计数字段（宽度由版本决定）
	stBody                 // 读取元素体（每个元素 4 字节小端 uint32）
	stChecksum             // 读取版本 3 末尾的校验字节
	stSkip                 // 丢弃超长记录声明的剩余字节
)

// Parser 逐字节增量解析记录流。
//
// 记录帧格式：版本字节(1/2/3) + 元素数（大端，宽度分别为 1/2/4 字节）
// + count 个 4 字节小端 uint32 元素；版本 3 在末尾追加 1 字节校验和，
// 校验和等于全部元素体字节按 uint8 累加（对 256 取模）。
// 每条完整且校验通过的记录产出一个 float64，即该记录中奇数元素的个数；
// 奇偶按 uint32 的最低位判定，对补码表示的负奇数同样成立。
type Parser struct {
	errs []ErrCode

	state  byte
	closed bool

	ver   byte // 当前记录的版本号
	width int  // 当前版本计数字段的字节宽度（1/2/4）

	count    uint64 // 当前记录头部声明的元素数
	hdrBytes int    // 计数字段已读字节数

	elemIdx int    // 已组包完成的元素数
	elemPos int    // 当前元素已组包的字节数（0..3）
	elem    uint32 // 当前元素的小端组包值
	odd     int    // 当前记录中奇数元素的个数
	sum     byte   // 版本 3 元素体字节的累加和

	skipLeft uint64 // 超长记录尚待丢弃的字节数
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

// Feed 喂入一段字节，返回本次调用内完整解出的各记录奇数个数。
//
// 畸形记录只产生对应的 ErrCode 编号、不产出结果，解析随即从后续字节
// 继续，因此本方法不会 panic，第二个返回值始终为 nil。
func (p *Parser) Feed(chunk []byte) ([]float64, error) {
	var out []float64
	for _, b := range chunk {
		switch p.state {
		case stVersion:
			if w, ok := width(b); ok {
				p.ver = b
				p.width = w
				p.count = 0
				p.hdrBytes = 0
				p.state = stCount
			} else {
				// 未知版本的头部宽度无从得知：只消费这一个版本字节，
				// 下一个字节直接按新的版本字节重新同步。
				p.errs = append(p.errs, ErrVersion)
			}

		case stCount:
			p.count = p.count<<8 | uint64(b)
			p.hdrBytes++
			if p.hdrBytes < p.width {
				continue
			}
			// 计数字段收齐，初始化当前记录的累计状态。
			p.odd = 0
			p.sum = 0
			p.elem = 0
			p.elemPos = 0
			p.elemIdx = 0
			switch {
			case p.count > MaxCount:
				// 长度可由计数精确推出：登记超长错误后按字节丢弃整条
				// 记录（含 v3 校验字节），再继续解析后续记录。
				p.errs = append(p.errs, ErrTooLong)
				p.skipLeft = p.count * 4
				if p.ver == 3 {
					p.skipLeft++ // 连同校验字节一起丢弃
				}
				p.state = stSkip
			case p.count == 0:
				if p.ver == 3 {
					// 空元素体仍有一个值为 0 的校验字节。
					p.state = stChecksum
				} else {
					out = append(out, 0)
					p.state = stVersion
				}
			default:
				p.state = stBody
			}

		case stBody:
			// 逐字节小端组包当前元素，同时累计 v3 校验和。
			p.elem |= uint32(b) << (8 * p.elemPos)
			p.sum += b
			p.elemPos++
			if p.elemPos < 4 {
				continue
			}
			// 最低位为 1 即奇数：uint32 补码表示下负奇数同样满足。
			if p.elem&1 == 1 {
				p.odd++
			}
			p.elem = 0
			p.elemPos = 0
			p.elemIdx++
			if uint64(p.elemIdx) < p.count {
				continue
			}
			if p.ver == 3 {
				p.state = stChecksum
			} else {
				out = append(out, float64(p.odd))
				p.state = stVersion
			}

		case stChecksum:
			if b == p.sum {
				out = append(out, float64(p.odd))
			} else {
				p.errs = append(p.errs, ErrChecksum)
			}
			p.state = stVersion

		case stSkip:
			p.skipLeft--
			if p.skipLeft == 0 {
				p.state = stVersion
			}
		}
	}
	return out, nil
}

// Close 结束解析。若流在一条记录的头部、元素体或校验字节中途结束，
// 追加一个 ErrTrunc 编号并返回非空错误；重复调用安全且不会重复上报。
// 停在 stSkip 的超长记录已上报过 ErrTooLong，不再重复计截断。
func (p *Parser) Close() error {
	if p.closed {
		return nil
	}
	p.closed = true
	switch p.state {
	case stCount, stBody, stChecksum:
		p.errs = append(p.errs, ErrTrunc)
		p.state = stVersion
		return errors.New("gparity: truncated record at end of stream")
	default:
		// stVersion：恰好停在记录边界；stSkip：超长记录已上报 ErrTooLong，
		// 其剩余字节本就属于要丢弃的内容，流尾不再重复计截断。
		return nil
	}
}

// Errors 返回错误编号序列（按出现顺序，包含 Close 上报的截断错误）。
func (p *Parser) Errors() []ErrCode {
	return p.errs
}
